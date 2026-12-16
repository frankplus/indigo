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
 \file indigo_stacker.h

 Decodes a frame (FITS, INDIGO RAW or a DSLR raw file), bins it (bayered frames become RGB
 superpixels), finds its stars, aligns it to the reference frame by rotation and translation
 and adds it to a running mean. Kept free of INDIGO bus calls so it can be tested on its own.
 */

#ifndef indigo_stacker_h
#define indigo_stacker_h

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define STACKER_MAX_STARS			100

typedef struct {
	int width;
	int height;
	int channels;					///< 1 (mono) or 3 (RGB, interleaved)
	float *data;					///< linear values, 0 to 1
} stacker_image;

typedef struct {
	double x;
	double y;
	double luminance;
} stacker_star;

/** Maps frame pixels to reference pixels: x' = cos * x - sin * y + dx, y' = sin * x + cos * y + dy. */
typedef struct {
	double cos_a;
	double sin_a;
	double dx;
	double dy;
	int matched;					///< star pairs used for the final fit
	double rms;						///< residual of the fit in binned pixels
} stacker_transform;

typedef struct {
	int width;
	int height;
	int channels;
	float *sum;
	uint16_t *count;
	int frames;
	stacker_star stars[STACKER_MAX_STARS];
	int star_count;
} stacker_stack;

/** Decodes a frame and bins it by `bin` (forced even for bayered frames). */
extern bool stacker_decode(const void *buffer, size_t size, int bin, stacker_image *image, char *message, size_t message_size);

/** The luminance of `image` as an INDIGO RAW 16-bit mono frame, e.g. for a plate solver. */
extern bool stacker_luminance_raw(const stacker_image *image, void **raw, long *size);

/** Finds up to `max` stars, brightest first. */
extern int stacker_find_stars(const stacker_image *image, stacker_star *stars, int max);

/** Finds the rotation and translation that maps `frame` stars onto `reference` stars. */
extern bool stacker_match(const stacker_star *reference, int reference_count, const stacker_star *frame, int frame_count, stacker_transform *transform);

/** Starts a stack with `image` as its reference frame. */
extern bool stacker_start(stacker_stack *stack, const stacker_image *image, const stacker_star *stars, int star_count);

/** Adds `image`, warped by `transform`, to the stack. */
extern bool stacker_add(stacker_stack *stack, const stacker_image *image, const stacker_transform *transform);

/** Renders the stack mean, auto-stretched, as a JPEG no larger than `max_size` on its long side (0: full size). */
extern bool stacker_jpeg(const stacker_stack *stack, int max_size, void **jpeg, unsigned long *jpeg_size);

/** Writes the stack mean as a 32-bit float FITS file (written to a temporary file, then renamed). */
extern bool stacker_save_fits(const stacker_stack *stack, const char *path, const char *object, double exposure);

/** Restores a stack from a FITS file written by stacker_save_fits(); the stars are found again. */
extern bool stacker_load_fits(stacker_stack *stack, const char *path, double *exposure);

extern void stacker_free_image(stacker_image *image);
extern void stacker_free_stack(stacker_stack *stack);

#ifdef __cplusplus
}
#endif

#endif /* indigo_stacker_h */
