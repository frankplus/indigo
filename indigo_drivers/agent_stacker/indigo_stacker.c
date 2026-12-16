// Copyright (c) 2026 Francesco Pham
// All rights reserved.
//
// You can use this software under the terms of 'INDIGO Astronomy
// open-source license' (see LICENSE.md).
//
// THIS SOFTWARE IS PROVIDED BY THE AUTHORS 'AS IS' AND ANY EXPRESS
// OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED
// WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
// ARE DISCLAIMED. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY
// DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
// DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE
// GOODS OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS
// INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
// WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
// NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
// SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

// version history
// 3.0 by Francesco Pham

/** INDIGO live stacker image pipeline
 \file indigo_stacker.c
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ctype.h>
#include <stdarg.h>
#include <limits.h>

#include <indigo/indigo_bus.h>
#include <indigo/indigo_raw_utils.h>
#include <indigo/indigo_ccd_driver.h>
#include <indigo/indigo_dslr_raw.h>

#include "indigo_stacker.h"

#define FITS_BLOCK						2880
#define FITS_CARD							80
#define STAR_RADIUS						8
#define TRIANGLE_STARS				20
#define TRIANGLE_MAX					(TRIANGLE_STARS * (TRIANGLE_STARS - 1) * (TRIANGLE_STARS - 2) / 6)
#define TRIANGLE_TOLERANCE		0.01
#define MIN_TRIANGLE_SIDE			10.0
#define MIN_MATCHED_STARS			4
#define REFINE_RADIUS					3.0
#define MAX_SCALE_ERROR				0.02

// -------------------------------------------------------------------------------- source access

typedef enum {
	SAMPLE_U8,
	SAMPLE_U16,							///< native byte order (INDIGO RAW, libraw)
	SAMPLE_I16_BE,					///< FITS BITPIX 16
	SAMPLE_I32_BE,					///< FITS BITPIX 32
	SAMPLE_F32_BE						///< FITS BITPIX -32
} sample_type;

typedef struct {
	const uint8_t *data;
	int width;
	int height;
	int channels;
	bool planar;
	sample_type type;
	double scale;
	double zero;
	double norm;
	char bayer[5];					///< "RGGB" etc., empty for mono or RGB sources
} source;

static inline double source_value(const source *src, int x, int y, int c) {
	size_t index = src->planar ? ((size_t)c * src->width * src->height + (size_t)y * src->width + x) : (((size_t)y * src->width + x) * src->channels + c);
	double value;
	switch (src->type) {
		case SAMPLE_U8:
			value = src->data[index];
			break;
		case SAMPLE_U16:
			value = ((const uint16_t *)src->data)[index];
			break;
		case SAMPLE_I16_BE: {
			const uint8_t *p = src->data + index * 2;
			value = (int16_t)((p[0] << 8) | p[1]);
			break;
		}
		case SAMPLE_I32_BE: {
			const uint8_t *p = src->data + index * 4;
			value = (int32_t)(((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]);
			break;
		}
		default: {
			const uint8_t *p = src->data + index * 4;
			uint32_t bits = ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
			float f;
			memcpy(&f, &bits, sizeof(f));
			value = isfinite(f) ? f : 0;
			break;
		}
	}
	return (value * src->scale + src->zero) * src->norm;
}

static int bayer_channel(const char *bayer, int x, int y) {
	switch (bayer[((y & 1) << 1) | (x & 1)]) {
		case 'R':
			return 0;
		case 'B':
			return 2;
		default:
			return 1;
	}
}

static bool bin_source(const source *src, int bin, stacker_image *image) {
	bool bayered = src->bayer[0] != 0 && src->channels == 1;
	if (bayered) {
		bin = bin < 2 ? 2 : bin & ~1;
	} else if (bin < 1) {
		bin = 1;
	}
	int width = src->width / bin;
	int height = src->height / bin;
	if (width < 16 || height < 16) {
		return false;
	}
	int channels = bayered ? 3 : src->channels;
	float *data = indigo_safe_malloc((size_t)width * height * channels * sizeof(float));
	for (int oy = 0; oy < height; oy++) {
		for (int ox = 0; ox < width; ox++) {
			double sums[3] = { 0, 0, 0 };
			int counts[3] = { 0, 0, 0 };
			for (int y = oy * bin; y < (oy + 1) * bin; y++) {
				for (int x = ox * bin; x < (ox + 1) * bin; x++) {
					if (bayered) {
						int c = bayer_channel(src->bayer, x, y);
						sums[c] += source_value(src, x, y, 0);
						counts[c]++;
					} else {
						for (int c = 0; c < channels; c++) {
							sums[c] += source_value(src, x, y, c);
							counts[c]++;
						}
					}
				}
			}
			float *out = data + ((size_t)oy * width + ox) * channels;
			for (int c = 0; c < channels; c++) {
				out[c] = counts[c] ? (float)(sums[c] / counts[c]) : 0;
			}
		}
	}
	image->width = width;
	image->height = height;
	image->channels = channels;
	image->data = data;
	return true;
}

// -------------------------------------------------------------------------------- decoders

static bool fits_card_value(const char *card, char *value, size_t value_size) {
	if (card[8] != '=') {
		return false;
	}
	const char *p = card + 9;
	const char *end = card + FITS_CARD;
	while (p < end && *p == ' ') {
		p++;
	}
	size_t length = 0;
	if (p < end && *p == '\'') {
		p++;
		while (p < end && *p != '\'' && length + 1 < value_size) {
			value[length++] = *p++;
		}
		while (length > 0 && value[length - 1] == ' ') {
			length--;
		}
	} else {
		while (p < end && *p != '/' && *p != ' ' && length + 1 < value_size) {
			value[length++] = *p++;
		}
	}
	value[length] = 0;
	return true;
}

static bool decode_fits(const uint8_t *buffer, size_t size, int bin, stacker_image *image, char *message, size_t message_size, double *exposure, int *frames) {
	int bitpix = 0, naxis = 0, naxis1 = 0, naxis2 = 0, naxis3 = 1;
	double bzero = 0, bscale = 1;
	char bayer[5] = "";
	size_t offset = 0;
	bool end = false;
	while (!end && offset + FITS_CARD <= size) {
		const char *card = (const char *)buffer + offset;
		char key[9], value[72];
		memcpy(key, card, 8);
		key[8] = 0;
		for (int i = 7; i >= 0 && key[i] == ' '; i--) {
			key[i] = 0;
		}
		offset += FITS_CARD;
		if (!strcmp(key, "END")) {
			end = true;
		} else if (fits_card_value(card, value, sizeof(value))) {
			if (!strcmp(key, "BITPIX")) {
				bitpix = atoi(value);
			} else if (!strcmp(key, "NAXIS")) {
				naxis = atoi(value);
			} else if (!strcmp(key, "NAXIS1")) {
				naxis1 = atoi(value);
			} else if (!strcmp(key, "NAXIS2")) {
				naxis2 = atoi(value);
			} else if (!strcmp(key, "NAXIS3")) {
				naxis3 = atoi(value);
			} else if (!strcmp(key, "BZERO")) {
				bzero = atof(value);
			} else if (!strcmp(key, "BSCALE")) {
				bscale = atof(value);
			} else if (!strcmp(key, "BAYERPAT") && strlen(value) == 4) {
				strcpy(bayer, value);
			} else if (exposure && !strcmp(key, "EXPTIME")) {
				*exposure = atof(value);
			} else if (frames && !strcmp(key, "STACKCNT")) {
				*frames = atoi(value);
			}
		}
	}
	offset = (offset + FITS_BLOCK - 1) / FITS_BLOCK * FITS_BLOCK;
	int bytes = abs(bitpix) / 8;
	if (!end || naxis < 2 || naxis1 <= 0 || naxis2 <= 0 || (naxis3 != 1 && naxis3 != 3) || (bitpix != 8 && bitpix != 16 && bitpix != 32 && bitpix != -32)) {
		snprintf(message, message_size, "Unsupported FITS image");
		return false;
	}
	if (offset + (size_t)naxis1 * naxis2 * naxis3 * bytes > size) {
		snprintf(message, message_size, "Truncated FITS image");
		return false;
	}
	source src = { buffer + offset, naxis1, naxis2, naxis3, true, SAMPLE_U8, bscale, bzero, 1.0 / 255, "" };
	if (bitpix == 16) {
		src.type = SAMPLE_I16_BE;
		src.norm = 1.0 / 65535;
	} else if (bitpix == 32) {
		src.type = SAMPLE_I32_BE;
		src.norm = 1.0 / 4294967295.0;
		if (bzero == 0) {
			src.zero = 2147483648.0;
		}
	} else if (bitpix == -32) {
		src.type = SAMPLE_F32_BE;
		src.norm = 1;
	}
	if (naxis3 == 1 && bayer[0]) {
		// INDIGO writes BAYERPAT as the pattern of the stored data; XBAYROFF and YBAYROFF only restate it relative to RGGB
		strcpy(src.bayer, bayer);
	}
	if (!bin_source(&src, bin, image)) {
		snprintf(message, message_size, "Image too small");
		return false;
	}
	if (bitpix == -32) {
		// float data from other software may be scaled to 0..65535: normalise by its maximum
		float max = 0;
		size_t count = (size_t)image->width * image->height * image->channels;
		for (size_t i = 0; i < count; i++) {
			if (image->data[i] > max) {
				max = image->data[i];
			}
		}
		if (max > 1.5f) {
			float scale = max > 65535.0f ? 1.0f / max : 1.0f / 65535.0f;
			for (size_t i = 0; i < count; i++) {
				image->data[i] *= scale;
			}
		}
	}
	return true;
}

static bool decode_indigo_raw(const uint8_t *buffer, size_t size, int bin, stacker_image *image, char *message, size_t message_size) {
	if (!indigo_validate_raw_image(buffer, (long)size)) {
		snprintf(message, message_size, "Invalid RAW image");
		return false;
	}
	indigo_raw_header *header = (indigo_raw_header *)buffer;
	source src = { buffer + sizeof(indigo_raw_header), (int)header->width, (int)header->height, 1, false, SAMPLE_U8, 1, 0, 1.0 / 255, "" };
	switch (header->signature) {
		case INDIGO_RAW_MONO16:
			src.type = SAMPLE_U16;
			src.norm = 1.0 / 65535;
			break;
		case INDIGO_RAW_RGB24:
			src.channels = 3;
			break;
		case INDIGO_RAW_RGB48:
			src.channels = 3;
			src.type = SAMPLE_U16;
			src.norm = 1.0 / 65535;
			break;
		default:
			break;
	}
	if (src.channels == 1 && indigo_is_bayered_image(header, size)) {
		size_t pixels = (size_t)header->width * header->height * (src.type == SAMPLE_U16 ? 2 : 1);
		const char *extension = (const char *)buffer + sizeof(indigo_raw_header) + pixels;
		const char *pattern = strstr(extension, "BAYERPAT");
		if (pattern) {
			pattern = strchr(pattern, '\'');
			if (pattern && strlen(pattern) > 5) {
				memcpy(src.bayer, pattern + 1, 4);
				src.bayer[4] = 0;
			}
		}
	}
	if (!bin_source(&src, bin, image)) {
		snprintf(message, message_size, "Image too small");
		return false;
	}
	return true;
}

static bool decode_dslr_raw(const uint8_t *buffer, size_t size, int bin, stacker_image *image, char *message, size_t message_size) {
	indigo_dslr_raw_image_s raw = { 0 };
	int result = indigo_dslr_raw_process_image((void *)buffer, size, &raw);
	if (result != 0 || raw.data == NULL || raw.colors != 1 || raw.bits != 16) {
		if (raw.data) {
			free(raw.data);
		}
		snprintf(message, message_size, "Unsupported image format");
		return false;
	}
	source src = { raw.data, raw.width, raw.height, 1, false, SAMPLE_U16, 1, 0, 1.0 / 65535, "" };
	if (strlen(raw.bayer_pattern) == 4) {
		strcpy(src.bayer, raw.bayer_pattern);
	}
	bool ok = bin_source(&src, bin, image);
	free(raw.data);
	if (!ok) {
		snprintf(message, message_size, "Image too small");
		return false;
	}
	// libraw keeps the sensor's black level: the stretch takes care of it
	return true;
}

bool stacker_decode(const void *buffer, size_t size, int bin, stacker_image *image, char *message, size_t message_size) {
	memset(image, 0, sizeof(*image));
	if (buffer == NULL || size < 16) {
		snprintf(message, message_size, "Empty image");
		return false;
	}
	const uint8_t *bytes = buffer;
	if (size >= FITS_BLOCK && !strncmp((const char *)bytes, "SIMPLE  =", 9)) {
		return decode_fits(bytes, size, bin, image, message, message_size, NULL, NULL);
	}
	uint32_t signature = ((const indigo_raw_header *)bytes)->signature;
	if (signature == INDIGO_RAW_MONO8 || signature == INDIGO_RAW_MONO16 || signature == INDIGO_RAW_RGB24 || signature == INDIGO_RAW_RGB48) {
		return decode_indigo_raw(bytes, size, bin, image, message, message_size);
	}
	return decode_dslr_raw(bytes, size, bin, image, message, message_size);
}

// -------------------------------------------------------------------------------- stars

static int compare_stars(const void *a, const void *b) {
	double la = ((const stacker_star *)a)->luminance, lb = ((const stacker_star *)b)->luminance;
	return la < lb ? 1 : la > lb ? -1 : 0;
}

static void luminance16(const stacker_image *image, uint16_t *luminance) {
	size_t pixels = (size_t)image->width * image->height;
	for (size_t i = 0; i < pixels; i++) {
		double value = 0;
		for (int c = 0; c < image->channels; c++) {
			value += image->data[i * image->channels + c];
		}
		value = value / image->channels * 65535.0;
		luminance[i] = value < 0 ? 0 : value > 65535 ? 65535 : (uint16_t)value;
	}
}

bool stacker_luminance_raw(const stacker_image *image, void **raw, long *size) {
	if (image->data == NULL) {
		return false;
	}
	size_t pixels = (size_t)image->width * image->height;
	*size = (long)(sizeof(indigo_raw_header) + pixels * sizeof(uint16_t));
	*raw = indigo_safe_malloc(*size);
	indigo_raw_header *header = *raw;
	header->signature = INDIGO_RAW_MONO16;
	header->width = image->width;
	header->height = image->height;
	luminance16(image, (uint16_t *)((uint8_t *)*raw + sizeof(indigo_raw_header)));
	return true;
}

int stacker_find_stars(const stacker_image *image, stacker_star *stars, int max) {
	size_t pixels = (size_t)image->width * image->height;
	uint16_t *luminance = indigo_safe_malloc(pixels * sizeof(uint16_t));
	luminance16(image, luminance);
	indigo_star_detection *found = indigo_safe_malloc(sizeof(indigo_star_detection) * STACKER_MAX_STARS);
	int found_count = 0;
	if (max > STACKER_MAX_STARS) {
		max = STACKER_MAX_STARS;
	}
	if (indigo_find_stars_precise(INDIGO_RAW_MONO16, luminance, STAR_RADIUS, image->width, image->height, STACKER_MAX_STARS, found, &found_count) != INDIGO_OK) {
		found_count = 0;
	}
	int count = 0;
	for (int i = 0; i < found_count && count < max; i++) {
		if (found[i].close_to_other) {
			continue;
		}
		stars[count].x = found[i].x;
		stars[count].y = found[i].y;
		stars[count].luminance = found[i].luminance;
		count++;
	}
	qsort(stars, count, sizeof(stacker_star), compare_stars);
	free(found);
	free(luminance);
	return count;
}

// -------------------------------------------------------------------------------- matching

typedef struct {
	float r1;								///< middle side / longest side
	float r2;								///< shortest side / longest side
	uint8_t v[3];						///< vertices opposite the longest, middle and shortest side
	int8_t chirality;
} triangle;

static double star_distance(const stacker_star *a, const stacker_star *b) {
	return hypot(a->x - b->x, a->y - b->y);
}

static int compare_triangles(const void *a, const void *b) {
	float ra = ((const triangle *)a)->r1, rb = ((const triangle *)b)->r1;
	return ra < rb ? -1 : ra > rb ? 1 : 0;
}

static int build_triangles(const stacker_star *stars, int count, triangle *triangles) {
	if (count > TRIANGLE_STARS) {
		count = TRIANGLE_STARS;
	}
	int n = 0;
	for (int i = 0; i < count; i++) {
		for (int j = i + 1; j < count; j++) {
			for (int k = j + 1; k < count; k++) {
				int v[3] = { i, j, k };
				// side s[m] is opposite vertex v[m]
				double s[3] = { star_distance(stars + j, stars + k), star_distance(stars + i, stars + k), star_distance(stars + i, stars + j) };
				for (int a = 0; a < 2; a++) {
					for (int b = a + 1; b < 3; b++) {
						if (s[b] > s[a]) {
							double ts = s[a];
							s[a] = s[b];
							s[b] = ts;
							int tv = v[a];
							v[a] = v[b];
							v[b] = tv;
						}
					}
				}
				if (s[2] < MIN_TRIANGLE_SIDE || s[2] / s[0] < 0.1) {
					continue;
				}
				const stacker_star *p0 = stars + v[0], *p1 = stars + v[1], *p2 = stars + v[2];
				double cross = (p1->x - p0->x) * (p2->y - p0->y) - (p1->y - p0->y) * (p2->x - p0->x);
				triangle *t = triangles + n++;
				t->r1 = (float)(s[1] / s[0]);
				t->r2 = (float)(s[2] / s[0]);
				t->v[0] = (uint8_t)v[0];
				t->v[1] = (uint8_t)v[1];
				t->v[2] = (uint8_t)v[2];
				t->chirality = cross > 0 ? 1 : -1;
			}
		}
	}
	qsort(triangles, n, sizeof(triangle), compare_triangles);
	return n;
}

/** Least-squares rotation and translation from pairs (frame -> reference), with an estimate of the scale. */
static bool fit_rigid(const stacker_star *reference, const stacker_star *frame, const int *pairs, int count, stacker_transform *transform, double *scale) {
	if (count < 2) {
		return false;
	}
	double rx = 0, ry = 0, fx = 0, fy = 0;
	for (int i = 0; i < count; i++) {
		rx += reference[pairs[2 * i + 1]].x;
		ry += reference[pairs[2 * i + 1]].y;
		fx += frame[pairs[2 * i]].x;
		fy += frame[pairs[2 * i]].y;
	}
	rx /= count;
	ry /= count;
	fx /= count;
	fy /= count;
	double sxx = 0, sxy = 0, norm = 0;
	for (int i = 0; i < count; i++) {
		double ax = reference[pairs[2 * i + 1]].x - rx, ay = reference[pairs[2 * i + 1]].y - ry;
		double bx = frame[pairs[2 * i]].x - fx, by = frame[pairs[2 * i]].y - fy;
		sxx += bx * ax + by * ay;
		sxy += bx * ay - by * ax;
		norm += bx * bx + by * by;
	}
	if (norm <= 0) {
		return false;
	}
	double angle = atan2(sxy, sxx);
	transform->cos_a = cos(angle);
	transform->sin_a = sin(angle);
	transform->dx = rx - (transform->cos_a * fx - transform->sin_a * fy);
	transform->dy = ry - (transform->sin_a * fx + transform->cos_a * fy);
	*scale = hypot(sxx, sxy) / norm;
	return true;
}

static void apply(const stacker_transform *t, double x, double y, double *ox, double *oy) {
	*ox = t->cos_a * x - t->sin_a * y + t->dx;
	*oy = t->sin_a * x + t->cos_a * y + t->dy;
}

static double residual(const stacker_transform *t, const stacker_star *reference, const stacker_star *frame) {
	double x, y;
	apply(t, frame->x, frame->y, &x, &y);
	return hypot(x - reference->x, y - reference->y);
}

static int compare_doubles(const void *a, const void *b) {
	double da = *(const double *)a, db = *(const double *)b;
	return da < db ? -1 : da > db ? 1 : 0;
}

bool stacker_match(const stacker_star *reference, int reference_count, const stacker_star *frame, int frame_count, stacker_transform *transform) {
	memset(transform, 0, sizeof(*transform));
	if (reference_count < MIN_MATCHED_STARS || frame_count < MIN_MATCHED_STARS) {
		return false;
	}
	triangle *ref_triangles = indigo_safe_malloc(sizeof(triangle) * TRIANGLE_MAX);
	triangle *frame_triangles = indigo_safe_malloc(sizeof(triangle) * TRIANGLE_MAX);
	int ref_n = build_triangles(reference, reference_count, ref_triangles);
	int frame_n = build_triangles(frame, frame_count, frame_triangles);
	int votes[TRIANGLE_STARS][TRIANGLE_STARS];
	memset(votes, 0, sizeof(votes));
	int lo = 0;
	for (int i = 0; i < frame_n; i++) {
		const triangle *f = frame_triangles + i;
		while (lo < ref_n && ref_triangles[lo].r1 < f->r1 - TRIANGLE_TOLERANCE) {
			lo++;
		}
		for (int j = lo; j < ref_n && ref_triangles[j].r1 <= f->r1 + TRIANGLE_TOLERANCE; j++) {
			const triangle *r = ref_triangles + j;
			if (r->chirality != f->chirality || fabsf(r->r2 - f->r2) > TRIANGLE_TOLERANCE) {
				continue;
			}
			for (int k = 0; k < 3; k++) {
				votes[f->v[k]][r->v[k]]++;
			}
		}
	}
	free(ref_triangles);
	free(frame_triangles);
	// each frame star takes the reference star it voted for most, if the vote is clear
	int pairs[2 * STACKER_MAX_STARS];
	int count = 0;
	int frame_limit = frame_count < TRIANGLE_STARS ? frame_count : TRIANGLE_STARS;
	int ref_limit = reference_count < TRIANGLE_STARS ? reference_count : TRIANGLE_STARS;
	for (int i = 0; i < frame_limit; i++) {
		int best = -1, best_votes = 0, second_votes = 0;
		for (int j = 0; j < ref_limit; j++) {
			if (votes[i][j] > best_votes) {
				second_votes = best_votes;
				best_votes = votes[i][j];
				best = j;
			} else if (votes[i][j] > second_votes) {
				second_votes = votes[i][j];
			}
		}
		if (best >= 0 && best_votes >= 2 && best_votes >= 2 * second_votes) {
			pairs[2 * count] = i;
			pairs[2 * count + 1] = best;
			count++;
		}
	}
	// drop the worst pairs until the fit holds together
	double scale = 0;
	while (count >= MIN_MATCHED_STARS) {
		if (!fit_rigid(reference, frame, pairs, count, transform, &scale)) {
			return false;
		}
		double residuals[STACKER_MAX_STARS], sorted[STACKER_MAX_STARS];
		int worst = 0;
		for (int i = 0; i < count; i++) {
			residuals[i] = sorted[i] = residual(transform, reference + pairs[2 * i + 1], frame + pairs[2 * i]);
			if (residuals[i] > residuals[worst]) {
				worst = i;
			}
		}
		qsort(sorted, count, sizeof(double), compare_doubles);
		double limit = fmax(2.0, 3.0 * sorted[count / 2]);
		if (residuals[worst] <= limit) {
			break;
		}
		pairs[2 * worst] = pairs[2 * (count - 1)];
		pairs[2 * worst + 1] = pairs[2 * (count - 1) + 1];
		count--;
	}
	if (count < MIN_MATCHED_STARS || fabs(scale - 1) > MAX_SCALE_ERROR) {
		return false;
	}
	// refine with every star that lands next to a reference star
	int refined = 0;
	int refined_pairs[2 * STACKER_MAX_STARS];
	for (int i = 0; i < frame_count; i++) {
		double x, y;
		apply(transform, frame[i].x, frame[i].y, &x, &y);
		int best = -1;
		double best_distance = REFINE_RADIUS;
		for (int j = 0; j < reference_count; j++) {
			double d = hypot(x - reference[j].x, y - reference[j].y);
			if (d < best_distance) {
				best_distance = d;
				best = j;
			}
		}
		if (best >= 0) {
			refined_pairs[2 * refined] = i;
			refined_pairs[2 * refined + 1] = best;
			refined++;
		}
	}
	if (refined >= count) {
		stacker_transform better;
		double better_scale;
		if (fit_rigid(reference, frame, refined_pairs, refined, &better, &better_scale)) {
			*transform = better;
			memcpy(pairs, refined_pairs, sizeof(int) * 2 * refined);
			count = refined;
		}
	}
	double sum = 0;
	for (int i = 0; i < count; i++) {
		double r = residual(transform, reference + pairs[2 * i + 1], frame + pairs[2 * i]);
		sum += r * r;
	}
	transform->matched = count;
	transform->rms = sqrt(sum / count);
	return true;
}

// -------------------------------------------------------------------------------- stack

bool stacker_start(stacker_stack *stack, const stacker_image *image, const stacker_star *stars, int star_count) {
	stacker_free_stack(stack);
	size_t values = (size_t)image->width * image->height * image->channels;
	stack->width = image->width;
	stack->height = image->height;
	stack->channels = image->channels;
	stack->sum = indigo_safe_malloc(values * sizeof(float));
	stack->count = indigo_safe_malloc((size_t)image->width * image->height * sizeof(uint16_t));
	memcpy(stack->sum, image->data, values * sizeof(float));
	for (size_t i = 0; i < (size_t)image->width * image->height; i++) {
		stack->count[i] = 1;
	}
	stack->frames = 1;
	stack->star_count = star_count > STACKER_MAX_STARS ? STACKER_MAX_STARS : star_count;
	memcpy(stack->stars, stars, sizeof(stacker_star) * stack->star_count);
	return true;
}

bool stacker_add(stacker_stack *stack, const stacker_image *image, const stacker_transform *t) {
	if (stack->sum == NULL || image->channels != stack->channels) {
		return false;
	}
	int channels = stack->channels;
	int width = image->width, height = image->height;
	// inverse transform: reference pixel (x, y) samples frame pixel (u, v)
	for (int y = 0; y < stack->height; y++) {
		double u = t->cos_a * (0 - t->dx) + t->sin_a * (y - t->dy);
		double v = -t->sin_a * (0 - t->dx) + t->cos_a * (y - t->dy);
		float *out = stack->sum + (size_t)y * stack->width * channels;
		uint16_t *count = stack->count + (size_t)y * stack->width;
		for (int x = 0; x < stack->width; x++, u += t->cos_a, v -= t->sin_a, out += channels, count++) {
			if (u < 0 || v < 0 || u >= width - 1 || v >= height - 1 || *count == UINT16_MAX) {
				continue;
			}
			int iu = (int)u, iv = (int)v;
			float fu = (float)(u - iu), fv = (float)(v - iv);
			const float *p00 = image->data + ((size_t)iv * width + iu) * channels;
			const float *p01 = p00 + channels;
			const float *p10 = p00 + (size_t)width * channels;
			const float *p11 = p10 + channels;
			for (int c = 0; c < channels; c++) {
				float top = p00[c] + (p01[c] - p00[c]) * fu;
				float bottom = p10[c] + (p11[c] - p10[c]) * fu;
				out[c] += top + (bottom - top) * fv;
			}
			(*count)++;
		}
	}
	stack->frames++;
	return true;
}

bool stacker_jpeg(const stacker_stack *stack, int max_size, void **jpeg, unsigned long *jpeg_size) {
	*jpeg = NULL;
	*jpeg_size = 0;
	if (stack->sum == NULL) {
		return false;
	}
	int factor = 1;
	int longest = stack->width > stack->height ? stack->width : stack->height;
	if (max_size > 0 && longest > max_size) {
		factor = (longest + max_size - 1) / max_size;
	}
	int width = stack->width / factor, height = stack->height / factor, channels = stack->channels;
	uint16_t *data = indigo_safe_malloc((size_t)width * height * channels * sizeof(uint16_t) + 1);
	for (int y = 0; y < height; y++) {
		for (int x = 0; x < width; x++) {
			for (int c = 0; c < channels; c++) {
				double sum = 0;
				int n = 0;
				for (int sy = y * factor; sy < (y + 1) * factor; sy++) {
					for (int sx = x * factor; sx < (x + 1) * factor; sx++) {
						size_t i = (size_t)sy * stack->width + sx;
						if (stack->count[i]) {
							sum += stack->sum[i * channels + c] / stack->count[i];
							n++;
						}
					}
				}
				double value = n ? sum / n * 65535.0 : 0;
				data[((size_t)y * width + x) * channels + c] = value < 0 ? 0 : value > 65535 ? 65535 : (uint16_t)value;
			}
		}
	}
	indigo_raw_to_jpeg_with_quality(NULL, data, width, height, channels == 3 ? 48 : 16, NULL, jpeg, jpeg_size, NULL, NULL, 0.25, -2.8, 0, 85);
	free(data);
	return *jpeg != NULL;
}

static void fits_card(FILE *file, int *cards, const char *format, ...) {
	char card[FITS_CARD + 1];
	va_list args;
	va_start(args, format);
	int length = vsnprintf(card, sizeof(card), format, args);
	va_end(args);
	if (length < 0) {
		length = 0;
	}
	if (length > FITS_CARD) {
		length = FITS_CARD;
	}
	memset(card + length, ' ', FITS_CARD - length);
	fwrite(card, 1, FITS_CARD, file);
	(*cards)++;
}

bool stacker_save_fits(const stacker_stack *stack, const char *path, const char *object, double exposure) {
	if (stack->sum == NULL) {
		return false;
	}
	char temporary[PATH_MAX];
	snprintf(temporary, sizeof(temporary), "%s.tmp", path);
	FILE *file = fopen(temporary, "wb");
	if (file == NULL) {
		return false;
	}
	char safe_object[69];
	int length = 0;
	for (const char *p = object ? object : ""; *p && length < 68; p++) {
		safe_object[length++] = *p == '\'' ? ' ' : *p;
	}
	safe_object[length] = 0;
	int cards = 0;
	fits_card(file, &cards, "SIMPLE  =                    T / file conforms to FITS standard");
	fits_card(file, &cards, "BITPIX  =                  -32 / 32-bit float");
	fits_card(file, &cards, "NAXIS   = %20d / number of axes", stack->channels == 3 ? 3 : 2);
	fits_card(file, &cards, "NAXIS1  = %20d / width", stack->width);
	fits_card(file, &cards, "NAXIS2  = %20d / height", stack->height);
	if (stack->channels == 3) {
		fits_card(file, &cards, "NAXIS3  =                    3 / RGB planes");
	}
	fits_card(file, &cards, "ROWORDER= 'TOP-DOWN'           / order of the rows");
	fits_card(file, &cards, "OBJECT  = '%s'", safe_object);
	fits_card(file, &cards, "EXPTIME = %20.3f / total integration [s]", exposure);
	fits_card(file, &cards, "STACKCNT= %20d / frames in the stack", stack->frames);
	fits_card(file, &cards, "CREATOR = 'INDIGO Live Stacker Agent'");
	fits_card(file, &cards, "END");
	char padding[FITS_CARD];
	memset(padding, ' ', sizeof(padding));
	while (cards % (FITS_BLOCK / FITS_CARD)) {
		fwrite(padding, 1, FITS_CARD, file);
		cards++;
	}
	size_t pixels = (size_t)stack->width * stack->height;
	uint8_t *row = indigo_safe_malloc((size_t)stack->width * 4);
	for (int c = 0; c < stack->channels; c++) {
		for (int y = 0; y < stack->height; y++) {
			for (int x = 0; x < stack->width; x++) {
				size_t i = (size_t)y * stack->width + x;
				float value = stack->count[i] ? stack->sum[i * stack->channels + c] / stack->count[i] : 0;
				uint32_t bits;
				memcpy(&bits, &value, sizeof(bits));
				uint8_t *p = row + (size_t)x * 4;
				p[0] = (uint8_t)(bits >> 24);
				p[1] = (uint8_t)(bits >> 16);
				p[2] = (uint8_t)(bits >> 8);
				p[3] = (uint8_t)bits;
			}
			fwrite(row, 1, (size_t)stack->width * 4, file);
		}
	}
	free(row);
	size_t data_size = pixels * stack->channels * 4;
	size_t remainder = data_size % FITS_BLOCK;
	if (remainder) {
		uint8_t zeros[FITS_BLOCK] = { 0 };
		fwrite(zeros, 1, FITS_BLOCK - remainder, file);
	}
	bool ok = fflush(file) == 0 && !ferror(file);
	ok = fclose(file) == 0 && ok;
	if (!ok || rename(temporary, path) != 0) {
		remove(temporary);
		return false;
	}
	return true;
}

bool stacker_load_fits(stacker_stack *stack, const char *path, double *exposure) {
	FILE *file = fopen(path, "rb");
	if (file == NULL) {
		return false;
	}
	fseek(file, 0, SEEK_END);
	long size = ftell(file);
	fseek(file, 0, SEEK_SET);
	if (size <= 0) {
		fclose(file);
		return false;
	}
	uint8_t *buffer = indigo_safe_malloc(size);
	bool read_ok = fread(buffer, 1, size, file) == (size_t)size;
	fclose(file);
	stacker_image image = { 0 };
	char message[128];
	int frames = 0;
	*exposure = 0;
	bool ok = read_ok && decode_fits(buffer, size, 1, &image, message, sizeof(message), exposure, &frames) && frames > 0;
	free(buffer);
	if (!ok) {
		stacker_free_image(&image);
		return false;
	}
	stacker_star stars[STACKER_MAX_STARS];
	int star_count = stacker_find_stars(&image, stars, STACKER_MAX_STARS);
	stacker_start(stack, &image, stars, star_count);
	// the file holds the mean: weigh it as `frames` frames
	size_t pixels = (size_t)image.width * image.height;
	uint16_t weight = frames > UINT16_MAX ? UINT16_MAX : (uint16_t)frames;
	for (size_t i = 0; i < pixels; i++) {
		for (int c = 0; c < image.channels; c++) {
			stack->sum[i * image.channels + c] *= weight;
		}
		stack->count[i] = weight;
	}
	stack->frames = frames;
	stacker_free_image(&image);
	return true;
}

void stacker_free_image(stacker_image *image) {
	if (image->data) {
		free(image->data);
	}
	memset(image, 0, sizeof(*image));
}

void stacker_free_stack(stacker_stack *stack) {
	if (stack->sum) {
		free(stack->sum);
	}
	if (stack->count) {
		free(stack->count);
	}
	memset(stack, 0, sizeof(*stack));
}
