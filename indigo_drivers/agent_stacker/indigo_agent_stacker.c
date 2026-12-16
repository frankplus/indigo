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

/** INDIGO Live Stacker agent
 \file indigo_agent_stacker.c

 Stacks the light frames an Imager Agent saves during a batch, live, and publishes the stack as a
 JPEG. Each batch belongs to a session: the observing night and the target. The target comes from
 the latest plate solution of any plate solver agent (the catalogue object that fills the field) or
 is typed by the user. With AGENT_STACKER_ORGANIZE enabled the camera saves the frames into
 ROOT/<night>/<target>/, next to the stack (stack.fits, stack.jpg) and its summary (session.txt).
 */

#define DRIVER_VERSION 0x03000001
#define DRIVER_NAME	"indigo_agent_stacker"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>
#include <time.h>
#include <assert.h>
#include <pthread.h>
#include <limits.h>
#include <stdarg.h>

#include <indigo/indigo_driver_xml.h>
#include <indigo/indigo_filter.h>
#include <indigo/indigo_align.h>
#include <indigo/indigo_uni_io.h>
#include <indigo/indigocat/indigocat_dso.h>

#include "indigo_agent_stacker.h"
#include "indigo_stacker.h"

#define DEVICE_PRIVATE_DATA										((stacker_private_data *)device->private_data)
#define CLIENT_PRIVATE_DATA										((stacker_private_data *)FILTER_CLIENT_CONTEXT->device->private_data)

#define STACKER_MAIN_GROUP										"Live stacking"
#define STACKER_SESSION_GROUP									"Session"

#define AGENT_STACKER_STACKING_PROPERTY				(DEVICE_PRIVATE_DATA->stacking_property)
#define AGENT_STACKER_STACKING_ENABLED_ITEM		(AGENT_STACKER_STACKING_PROPERTY->items + 0)
#define AGENT_STACKER_STACKING_DISABLED_ITEM	(AGENT_STACKER_STACKING_PROPERTY->items + 1)

#define AGENT_STACKER_SETTINGS_PROPERTY				(DEVICE_PRIVATE_DATA->settings_property)
#define AGENT_STACKER_SETTINGS_BIN_ITEM				(AGENT_STACKER_SETTINGS_PROPERTY->items + 0)
#define AGENT_STACKER_SETTINGS_MIN_STARS_ITEM	(AGENT_STACKER_SETTINGS_PROPERTY->items + 1)
#define AGENT_STACKER_SETTINGS_PREVIEW_SIZE_ITEM	(AGENT_STACKER_SETTINGS_PROPERTY->items + 2)
#define AGENT_STACKER_SETTINGS_SAVE_INTERVAL_ITEM	(AGENT_STACKER_SETTINGS_PROPERTY->items + 3)

#define AGENT_STACKER_ORGANIZE_PROPERTY				(DEVICE_PRIVATE_DATA->organize_property)
#define AGENT_STACKER_ORGANIZE_ENABLED_ITEM		(AGENT_STACKER_ORGANIZE_PROPERTY->items + 0)
#define AGENT_STACKER_ORGANIZE_DISABLED_ITEM	(AGENT_STACKER_ORGANIZE_PROPERTY->items + 1)

#define AGENT_STACKER_FOLDERS_PROPERTY				(DEVICE_PRIVATE_DATA->folders_property)
#define AGENT_STACKER_FOLDERS_ROOT_ITEM				(AGENT_STACKER_FOLDERS_PROPERTY->items + 0)

#define AGENT_STACKER_TARGET_PROPERTY					(DEVICE_PRIVATE_DATA->target_property)
#define AGENT_STACKER_TARGET_ID_ITEM					(AGENT_STACKER_TARGET_PROPERTY->items + 0)
#define AGENT_STACKER_TARGET_NAME_ITEM				(AGENT_STACKER_TARGET_PROPERTY->items + 1)

#define AGENT_STACKER_SESSION_PROPERTY				(DEVICE_PRIVATE_DATA->session_property)
#define AGENT_STACKER_SESSION_NIGHT_ITEM			(AGENT_STACKER_SESSION_PROPERTY->items + 0)
#define AGENT_STACKER_SESSION_FOLDER_ITEM			(AGENT_STACKER_SESSION_PROPERTY->items + 1)
#define AGENT_STACKER_SESSION_SOURCE_ITEM			(AGENT_STACKER_SESSION_PROPERTY->items + 2)

#define AGENT_STACKER_STATS_PROPERTY					(DEVICE_PRIVATE_DATA->stats_property)
#define AGENT_STACKER_STATS_FRAMES_ITEM				(AGENT_STACKER_STATS_PROPERTY->items + 0)
#define AGENT_STACKER_STATS_REJECTED_ITEM			(AGENT_STACKER_STATS_PROPERTY->items + 1)
#define AGENT_STACKER_STATS_EXPOSURE_ITEM			(AGENT_STACKER_STATS_PROPERTY->items + 2)
#define AGENT_STACKER_STATS_STARS_ITEM				(AGENT_STACKER_STATS_PROPERTY->items + 3)
#define AGENT_STACKER_STATS_MATCHED_ITEM			(AGENT_STACKER_STATS_PROPERTY->items + 4)
#define AGENT_STACKER_STATS_SHIFT_X_ITEM			(AGENT_STACKER_STATS_PROPERTY->items + 5)
#define AGENT_STACKER_STATS_SHIFT_Y_ITEM			(AGENT_STACKER_STATS_PROPERTY->items + 6)
#define AGENT_STACKER_STATS_ROTATION_ITEM			(AGENT_STACKER_STATS_PROPERTY->items + 7)
#define AGENT_STACKER_STATS_RMS_ITEM					(AGENT_STACKER_STATS_PROPERTY->items + 8)
#define AGENT_STACKER_STATS_TIME_ITEM					(AGENT_STACKER_STATS_PROPERTY->items + 9)

#define AGENT_STACKER_IMAGE_PROPERTY					(DEVICE_PRIVATE_DATA->image_property)
#define AGENT_STACKER_IMAGE_ITEM							(AGENT_STACKER_IMAGE_PROPERTY->items + 0)

#define AGENT_STACKER_RESET_PROPERTY					(DEVICE_PRIVATE_DATA->reset_property)
#define AGENT_STACKER_RESET_ITEM							(AGENT_STACKER_RESET_PROPERTY->items + 0)

#define AGENT_STACKER_SESSIONS_PROPERTY				(DEVICE_PRIVATE_DATA->sessions_property)

#define AGENT_STACKER_SESSION_IMAGE_PROPERTY	(DEVICE_PRIVATE_DATA->session_image_property)
#define AGENT_STACKER_SESSION_IMAGE_ITEM			(AGENT_STACKER_SESSION_IMAGE_PROPERTY->items + 0)

#define COPY_STRING(target, source)						snprintf(target, sizeof(target), "%s", source)
#define IMAGER_AGENT_PREFIX										"Imager Agent"
#define MAX_SESSIONS													100
#define WCS_FRESHNESS													600		///< a plate solution older than this (s) does not name a new session
#define SOURCE_CATALOG												"catalog"
#define SOURCE_MANUAL													"manual"
#define SOURCE_PREVIOUS												"previous"
#define SOURCE_NONE														""

typedef struct {
	indigo_property *stacking_property;
	indigo_property *settings_property;
	indigo_property *organize_property;
	indigo_property *folders_property;
	indigo_property *target_property;
	indigo_property *session_property;
	indigo_property *stats_property;
	indigo_property *image_property;
	indigo_property *reset_property;
	indigo_property *sessions_property;
	indigo_property *session_image_property;
	pthread_mutex_t mutex;								///< stack and session state; held while a frame is processed
	stacker_stack stack;
	char stack_folder[PATH_MAX];						///< session folder the stack in memory belongs to
	bool session_open;
	char session_folder[PATH_MAX];
	char night[16];
	int batch_frames;
	int unsaved_frames;
	double exposure_total;
	int rejected;
	void *image;
	unsigned long image_size;
	void *session_image;
	unsigned long session_image_size;
	// snooped from the imager agent, written on bus callbacks only
	volatile bool batch_running;
	bool light_frame;
	bool upload_client;
	double batch_exposure;
	char camera_folder[PATH_MAX];
	char last_file[PATH_MAX];
	char solver[INDIGO_NAME_SIZE];					///< a plate solver agent that takes uploaded images
	double solve_requested;
	bool solve_pending;										///< the next solution names the session that asked for it
	// latest plate solution, J2000
	bool wcs_valid;
	double wcs_ra, wcs_dec, wcs_width, wcs_height;
	time_t wcs_time;
} stacker_private_data;

typedef struct {
	indigo_device *device;
	char path[PATH_MAX];
	char url[INDIGO_VALUE_SIZE];
	void *data;
	long size;
	double exposure;
} frame_task;

// -------------------------------------------------------------------------------- helpers

static const char *current_imager(indigo_device *device) {
	char *name = indigo_filter_first_related_agent(device, IMAGER_AGENT_PREFIX);
	if (name) {
		return name;
	}
	// nothing selected: the first imager agent on the bus
	for (int i = 0; i < FILTER_RELATED_AGENT_LIST_PROPERTY->count; i++) {
		indigo_item *item = FILTER_RELATED_AGENT_LIST_PROPERTY->items + i;
		if (!strncmp(item->name, IMAGER_AGENT_PREFIX, strlen(IMAGER_AGENT_PREFIX))) {
			return item->name;
		}
	}
	return NULL;
}

static void night_of(time_t now, char *night, size_t size) {
	// an observing night is named after the evening it starts: before noon belongs to the day before
	now -= 12 * 3600;
	struct tm local;
	localtime_r(&now, &local);
	strftime(night, size, "%Y-%m-%d", &local);
}

static void folder_name(const char *id, char *out, size_t size) {
	size_t n = 0;
	for (const char *p = id; *p && n + 1 < size; p++) {
		unsigned char c = (unsigned char)*p;
		out[n++] = (isalnum(c) || c == '-' || c == '+' || c == '.') ? (char)c : '_';
	}
	out[n] = 0;
	if (n == 0) {
		snprintf(out, size, "Unknown");
	}
}

static void join_path(char *out, size_t size, const char *folder, const char *name) {
	size_t length = strlen(folder);
	snprintf(out, size, "%s%s%s", folder, length && folder[length - 1] == '/' ? "" : "/", name);
}

static bool path_exists(const char *path) {
	return indigo_uni_is_readable(path);
}

static double angular_distance(double ra1, double dec1, double ra2, double dec2) {
	double d1 = dec1 * DEG2RAD, d2 = dec2 * DEG2RAD, dra = (ra1 - ra2) * 15 * DEG2RAD;
	double c = sin(d1) * sin(d2) + cos(d1) * cos(d2) * cos(dra);
	return acos(c > 1 ? 1 : c < -1 ? -1 : c) * RAD2DEG;
}

/** The catalogue object that best fills a field: big, bright and near the centre. */
static bool identify_target(double ra, double dec, double width, double height, char *id, size_t id_size, char *name, size_t name_size) {
	double field = fmax(width, height);
	if (field <= 0) {
		field = 1;
	}
	double radius = field / 2;
	indigocat_dso_entry *best = NULL;
	double best_score = -INFINITY;
	for (indigocat_dso_entry *entry = indigocat_get_dso_data(); entry->id; entry++) {
		double size = entry->r1 / 60.0;
		double distance = angular_distance(ra, dec, entry->ra, entry->dec);
		if (distance > radius + size / 2) {
			continue;
		}
		double mag = entry->mag > 0 && entry->mag < 30 ? entry->mag : 15;
		double score = 1.5 * fmin(size, field) / field - distance / radius - 0.5 * mag / 15;
		if (score > best_score) {
			best_score = score;
			best = entry;
		}
	}
	if (best == NULL) {
		return false;
	}
	// "M42, Great Orion Nebula, Orion Nebula": Messier number first, then the common name
	const char *names = best->name ? best->name : "";
	char first[INDIGO_VALUE_SIZE] = "", second[INDIGO_VALUE_SIZE] = "";
	const char *comma = strchr(names, ',');
	snprintf(first, sizeof(first), "%.*s", comma ? (int)(comma - names) : (int)strlen(names), names);
	if (comma) {
		const char *rest = comma + 1;
		while (*rest == ' ') {
			rest++;
		}
		const char *next = strchr(rest, ',');
		snprintf(second, sizeof(second), "%.*s", next ? (int)(next - rest) : (int)strlen(rest), rest);
	}
	if (first[0] == 'M' && isdigit((unsigned char)first[1])) {
		snprintf(id, id_size, "%s", first);
		snprintf(name, name_size, "%s", second);
	} else {
		// "NGC7000" -> "NGC 7000"
		const char *digits = best->id;
		while (*digits && !isdigit((unsigned char)*digits)) {
			digits++;
		}
		if (digits != best->id && *digits) {
			snprintf(id, id_size, "%.*s %s", (int)(digits - best->id), best->id, digits);
		} else {
			snprintf(id, id_size, "%s", best->id);
		}
		snprintf(name, name_size, "%s", first);
	}
	return true;
}

static void format_duration(double seconds, char *out, size_t size) {
	int total = (int)(seconds + 0.5);
	if (total >= 3600) {
		snprintf(out, size, "%dh %02dm", total / 3600, (total % 3600) / 60);
	} else if (total >= 60) {
		snprintf(out, size, "%dm %02ds", total / 60, total % 60);
	} else {
		snprintf(out, size, "%ds", total);
	}
}

static bool read_file(const char *path, void **data, long *size) {
	FILE *file = fopen(path, "rb");
	if (file == NULL) {
		return false;
	}
	fseek(file, 0, SEEK_END);
	*size = ftell(file);
	fseek(file, 0, SEEK_SET);
	if (*size <= 0) {
		fclose(file);
		return false;
	}
	*data = indigo_safe_malloc(*size);
	bool ok = fread(*data, 1, *size, file) == (size_t)*size;
	fclose(file);
	if (!ok) {
		free(*data);
		*data = NULL;
	}
	return ok;
}

// -------------------------------------------------------------------------------- session summary (session.txt)

typedef struct {
	char id[INDIGO_VALUE_SIZE];
	char name[INDIGO_VALUE_SIZE];
	char source[32];
	int frames;
	int rejected;
	double exposure;
} session_summary;

static bool read_summary(const char *folder, session_summary *summary) {
	char path[PATH_MAX];
	join_path(path, sizeof(path), folder, "session.txt");
	FILE *file = fopen(path, "r");
	memset(summary, 0, sizeof(*summary));
	if (file == NULL) {
		return false;
	}
	char line[INDIGO_VALUE_SIZE + 32];
	while (fgets(line, sizeof(line), file)) {
		line[strcspn(line, "\r\n")] = 0;
		char *value = strchr(line, '=');
		if (value == NULL) {
			continue;
		}
		*value++ = 0;
		if (!strcmp(line, "id")) {
			snprintf(summary->id, sizeof(summary->id), "%s", value);
		} else if (!strcmp(line, "name")) {
			snprintf(summary->name, sizeof(summary->name), "%s", value);
		} else if (!strcmp(line, "source")) {
			snprintf(summary->source, sizeof(summary->source), "%s", value);
		} else if (!strcmp(line, "frames")) {
			summary->frames = atoi(value);
		} else if (!strcmp(line, "rejected")) {
			summary->rejected = atoi(value);
		} else if (!strcmp(line, "exposure")) {
			summary->exposure = atof(value);
		}
	}
	fclose(file);
	return true;
}

static void write_summary(indigo_device *device) {
	if (!DEVICE_PRIVATE_DATA->session_folder[0]) {
		return;
	}
	char path[PATH_MAX], temporary[PATH_MAX];
	join_path(path, sizeof(path), DEVICE_PRIVATE_DATA->session_folder, "session.txt");
	snprintf(temporary, sizeof(temporary), "%s.tmp", path);
	FILE *file = fopen(temporary, "w");
	if (file == NULL) {
		return;
	}
	fprintf(file, "id=%s\nname=%s\nsource=%s\nnight=%s\nframes=%d\nrejected=%d\nexposure=%.3f\nupdated=%ld\n", AGENT_STACKER_TARGET_ID_ITEM->text.value, AGENT_STACKER_TARGET_NAME_ITEM->text.value, AGENT_STACKER_SESSION_SOURCE_ITEM->text.value, DEVICE_PRIVATE_DATA->night, DEVICE_PRIVATE_DATA->stack.frames, DEVICE_PRIVATE_DATA->rejected, DEVICE_PRIVATE_DATA->exposure_total, (long)time(NULL));
	bool ok = fclose(file) == 0;
	if (!ok || rename(temporary, path) != 0) {
		remove(temporary);
	}
}

// -------------------------------------------------------------------------------- published state

static void publish_blob(indigo_property *property, void **buffer, unsigned long *buffer_size, const void *data, unsigned long size) {
	if (*buffer == NULL || *buffer_size < size) {
		*buffer = indigo_safe_realloc(*buffer, size);
	}
	*buffer_size = size;
	memcpy(*buffer, data, size);
	property->items[0].blob.value = *buffer;
	property->items[0].blob.size = size;
	strcpy(property->items[0].blob.format, ".jpeg");
	property->state = INDIGO_OK_STATE;
}

static void update_stats(indigo_device *device, indigo_property_state state, const char *message) {
	AGENT_STACKER_STATS_FRAMES_ITEM->number.value = DEVICE_PRIVATE_DATA->stack.frames;
	AGENT_STACKER_STATS_REJECTED_ITEM->number.value = DEVICE_PRIVATE_DATA->rejected;
	AGENT_STACKER_STATS_EXPOSURE_ITEM->number.value = DEVICE_PRIVATE_DATA->exposure_total;
	AGENT_STACKER_STATS_PROPERTY->state = state;
	if (message) {
		indigo_update_property(device, AGENT_STACKER_STATS_PROPERTY, "%s", message);
	} else {
		indigo_update_property(device, AGENT_STACKER_STATS_PROPERTY, NULL);
	}
}

static void update_session(indigo_device *device) {
	indigo_set_text_item_value(AGENT_STACKER_SESSION_NIGHT_ITEM, DEVICE_PRIVATE_DATA->night);
	indigo_set_text_item_value(AGENT_STACKER_SESSION_FOLDER_ITEM, DEVICE_PRIVATE_DATA->session_folder);
	AGENT_STACKER_SESSION_PROPERTY->state = DEVICE_PRIVATE_DATA->session_open ? INDIGO_BUSY_STATE : INDIGO_OK_STATE;
	indigo_update_property(device, AGENT_STACKER_SESSION_PROPERTY, NULL);
	AGENT_STACKER_TARGET_PROPERTY->state = INDIGO_OK_STATE;
	indigo_update_property(device, AGENT_STACKER_TARGET_PROPERTY, NULL);
}

static void set_target(indigo_device *device, const char *id, const char *name, const char *source) {
	indigo_set_text_item_value(AGENT_STACKER_TARGET_ID_ITEM, id);
	indigo_set_text_item_value(AGENT_STACKER_TARGET_NAME_ITEM, name);
	indigo_set_text_item_value(AGENT_STACKER_SESSION_SOURCE_ITEM, source);
}

static void publish_stack(indigo_device *device) {
	void *jpeg = NULL;
	unsigned long jpeg_size = 0;
	if (!stacker_jpeg(&DEVICE_PRIVATE_DATA->stack, (int)AGENT_STACKER_SETTINGS_PREVIEW_SIZE_ITEM->number.value, &jpeg, &jpeg_size)) {
		return;
	}
	publish_blob(AGENT_STACKER_IMAGE_PROPERTY, &DEVICE_PRIVATE_DATA->image, &DEVICE_PRIVATE_DATA->image_size, jpeg, jpeg_size);
	indigo_update_property(device, AGENT_STACKER_IMAGE_PROPERTY, NULL);
	if (DEVICE_PRIVATE_DATA->session_folder[0]) {
		char path[PATH_MAX], temporary[PATH_MAX];
		join_path(path, sizeof(path), DEVICE_PRIVATE_DATA->session_folder, "stack.jpg");
		snprintf(temporary, sizeof(temporary), "%s.tmp", path);
		FILE *file = fopen(temporary, "wb");
		if (file) {
			bool ok = fwrite(jpeg, 1, jpeg_size, file) == jpeg_size;
			ok = fclose(file) == 0 && ok;
			if (!ok || rename(temporary, path) != 0) {
				remove(temporary);
			}
		}
	}
	free(jpeg);
}

static void save_stack(indigo_device *device) {
	if (DEVICE_PRIVATE_DATA->stack.sum == NULL || !DEVICE_PRIVATE_DATA->session_folder[0]) {
		return;
	}
	char path[PATH_MAX];
	join_path(path, sizeof(path), DEVICE_PRIVATE_DATA->session_folder, "stack.fits");
	if (stacker_save_fits(&DEVICE_PRIVATE_DATA->stack, path, AGENT_STACKER_TARGET_ID_ITEM->text.value, DEVICE_PRIVATE_DATA->exposure_total)) {
		DEVICE_PRIVATE_DATA->unsaved_frames = 0;
	} else {
		indigo_send_message(device, NULL, "Can't save %s", path);
	}
	write_summary(device);
}

static int compare_names_descending(const void *a, const void *b) {
	return strcmp(*(char * const *)b, *(char * const *)a);
}

static bool is_night_folder(const char *name) {
	return strlen(name) == 10 && isdigit((unsigned char)name[0]) && name[4] == '-' && name[7] == '-';
}

static bool is_visible(const char *name) {
	return name[0] != '.';
}

/** Lists ROOT/<night>/<target>/ folders that hold a session summary, newest night first. */
static void scan_sessions(indigo_device *device) {
	const char *root = AGENT_STACKER_FOLDERS_ROOT_ITEM->text.value;
	char selected[INDIGO_NAME_SIZE] = "";
	for (int i = 0; i < AGENT_STACKER_SESSIONS_PROPERTY->count; i++) {
		if (AGENT_STACKER_SESSIONS_PROPERTY->items[i].sw.value) {
			INDIGO_COPY_NAME(selected, AGENT_STACKER_SESSIONS_PROPERTY->items[i].name);
		}
	}
	indigo_delete_property(device, AGENT_STACKER_SESSIONS_PROPERTY, NULL);
	AGENT_STACKER_SESSIONS_PROPERTY = indigo_resize_property(AGENT_STACKER_SESSIONS_PROPERTY, MAX_SESSIONS);
	int count = 0;
	char **nights = NULL;
	int night_count = root[0] ? indigo_uni_scandir(root, &nights, is_night_folder) : -1;
	if (night_count > 0) {
		qsort(nights, night_count, sizeof(char *), compare_names_descending);
		for (int i = 0; i < night_count; i++) {
			char night_folder[PATH_MAX];
			join_path(night_folder, sizeof(night_folder), root, nights[i]);
			char **targets = NULL;
			int target_count = indigo_uni_scandir(night_folder, &targets, is_visible);
			for (int j = 0; j < target_count; j++) {
				char folder[PATH_MAX];
				join_path(folder, sizeof(folder), night_folder, targets[j]);
				session_summary summary;
				if (count < MAX_SESSIONS && read_summary(folder, &summary)) {
					char name[INDIGO_NAME_SIZE], label[INDIGO_VALUE_SIZE], duration[32];
					snprintf(name, sizeof(name), "%s/%s", nights[i], targets[j]);
					format_duration(summary.exposure, duration, sizeof(duration));
					snprintf(label, sizeof(label), "%s%s%s%s, %d frames, %s", summary.id[0] ? summary.id : targets[j], summary.name[0] ? " (" : "", summary.name, summary.name[0] ? ")" : "", summary.frames, duration);
					indigo_init_switch_item(AGENT_STACKER_SESSIONS_PROPERTY->items + count, name, label, !strcmp(name, selected));
					count++;
				}
				free(targets[j]);
			}
			if (targets) {
				free(targets);
			}
			free(nights[i]);
		}
	}
	if (nights) {
		free(nights);
	}
	AGENT_STACKER_SESSIONS_PROPERTY->count = count;
	AGENT_STACKER_SESSIONS_PROPERTY->state = INDIGO_OK_STATE;
	indigo_define_property(device, AGENT_STACKER_SESSIONS_PROPERTY, NULL);
}

// -------------------------------------------------------------------------------- sessions

static void point_camera(indigo_device *device, const char *folder, const char *object) {
	const char *imager = current_imager(device);
	if (imager == NULL || !AGENT_STACKER_ORGANIZE_ENABLED_ITEM->sw.value) {
		return;
	}
	char dir[PATH_MAX];
	snprintf(dir, sizeof(dir), "%s%s", folder, folder[0] && folder[strlen(folder) - 1] != '/' ? "/" : "");
	const char *names[] = { CCD_LOCAL_MODE_DIR_ITEM_NAME, CCD_LOCAL_MODE_OBJECT_ITEM_NAME };
	const char *values[] = { dir, object };
	indigo_change_text_property(FILTER_DEVICE_CONTEXT->client, imager, CCD_LOCAL_MODE_PROPERTY_NAME, 2, names, values);
}

static void ensure_root(indigo_device *device) {
	if (AGENT_STACKER_FOLDERS_ROOT_ITEM->text.value[0]) {
		return;
	}
	// first use: sessions go where the camera saved its frames so far
	const char *root = DEVICE_PRIVATE_DATA->camera_folder[0] ? DEVICE_PRIVATE_DATA->camera_folder : indigo_uni_home_folder();
	indigo_set_text_item_value(AGENT_STACKER_FOLDERS_ROOT_ITEM, root);
	indigo_update_property(device, AGENT_STACKER_FOLDERS_PROPERTY, NULL);
	indigo_save_property(device, NULL, AGENT_STACKER_FOLDERS_PROPERTY);
	if (DEVICE_CONTEXT->property_save_file_handle != NULL) {
		indigo_uni_close(&DEVICE_CONTEXT->property_save_file_handle);
	}
	// sessions of earlier nights may already be there
	scan_sessions(device);
}

static void session_folder_for(indigo_device *device, const char *night, const char *id, char *folder, size_t size) {
	char night_folder[PATH_MAX], name[INDIGO_VALUE_SIZE];
	join_path(night_folder, sizeof(night_folder), AGENT_STACKER_FOLDERS_ROOT_ITEM->text.value, night);
	if (id[0]) {
		folder_name(id, name, sizeof(name));
	} else {
		time_t now = time(NULL);
		struct tm local;
		localtime_r(&now, &local);
		strftime(name, sizeof(name), "Unknown-%H%M", &local);
	}
	join_path(folder, size, night_folder, name);
}

/** Loads the stack of `folder` from disk, or starts empty. Called with the mutex held. */
static void load_stack(indigo_device *device, const char *folder) {
	if (!strcmp(DEVICE_PRIVATE_DATA->stack_folder, folder)) {
		return;
	}
	stacker_free_stack(&DEVICE_PRIVATE_DATA->stack);
	DEVICE_PRIVATE_DATA->exposure_total = 0;
	DEVICE_PRIVATE_DATA->rejected = 0;
	char path[PATH_MAX];
	join_path(path, sizeof(path), folder, "stack.fits");
	double exposure = 0;
	if (path_exists(path) && stacker_load_fits(&DEVICE_PRIVATE_DATA->stack, path, &exposure)) {
		session_summary summary;
		DEVICE_PRIVATE_DATA->exposure_total = exposure;
		if (read_summary(folder, &summary)) {
			DEVICE_PRIVATE_DATA->rejected = summary.rejected;
		}
		indigo_send_message(device, NULL, "Resumed the stack of %s, %d frames", folder, DEVICE_PRIVATE_DATA->stack.frames);
	}
	COPY_STRING(DEVICE_PRIVATE_DATA->stack_folder, folder);
}

/** A batch started: open the session of tonight's target. */
static void *batch_started(indigo_device *device) {
	pthread_mutex_lock(&DEVICE_PRIVATE_DATA->mutex);
	ensure_root(device);
	char night[16];
	night_of(time(NULL), night, sizeof(night));
	char id[INDIGO_VALUE_SIZE] = "", name[INDIGO_VALUE_SIZE] = "", source[32] = SOURCE_NONE;
	bool same_night = !strcmp(night, DEVICE_PRIVATE_DATA->night);
	if (DEVICE_PRIVATE_DATA->wcs_valid && time(NULL) - DEVICE_PRIVATE_DATA->wcs_time < WCS_FRESHNESS && identify_target(DEVICE_PRIVATE_DATA->wcs_ra, DEVICE_PRIVATE_DATA->wcs_dec, DEVICE_PRIVATE_DATA->wcs_width, DEVICE_PRIVATE_DATA->wcs_height, id, sizeof(id), name, sizeof(name))) {
		strcpy(source, SOURCE_CATALOG);
	} else if (!strcmp(AGENT_STACKER_SESSION_SOURCE_ITEM->text.value, SOURCE_MANUAL) && AGENT_STACKER_TARGET_ID_ITEM->text.value[0]) {
		INDIGO_COPY_VALUE(id, AGENT_STACKER_TARGET_ID_ITEM->text.value);
		INDIGO_COPY_VALUE(name, AGENT_STACKER_TARGET_NAME_ITEM->text.value);
		strcpy(source, SOURCE_MANUAL);
	} else if (same_night && AGENT_STACKER_TARGET_ID_ITEM->text.value[0]) {
		// no new solution: still on the target of the previous batch, until a frame says otherwise
		INDIGO_COPY_VALUE(id, AGENT_STACKER_TARGET_ID_ITEM->text.value);
		INDIGO_COPY_VALUE(name, AGENT_STACKER_TARGET_NAME_ITEM->text.value);
		strcpy(source, SOURCE_PREVIOUS);
	}
	char folder[PATH_MAX];
	session_folder_for(device, night, id, folder, sizeof(folder));
	if (!indigo_uni_mkdir(folder)) {
		indigo_send_message(device, NULL, "Can't create %s", folder);
	}
	COPY_STRING(DEVICE_PRIVATE_DATA->night, night);
	COPY_STRING(DEVICE_PRIVATE_DATA->session_folder, folder);
	DEVICE_PRIVATE_DATA->session_open = true;
	DEVICE_PRIVATE_DATA->batch_frames = 0;
	set_target(device, id, name, source);
	load_stack(device, folder);
	point_camera(device, folder, id);
	update_session(device);
	update_stats(device, INDIGO_OK_STATE, NULL);
	if (DEVICE_PRIVATE_DATA->stack.frames > 0) {
		publish_stack(device);
	}
	indigo_send_message(device, NULL, "Session %s/%s started", night, id[0] ? id : "unknown target");
	pthread_mutex_unlock(&DEVICE_PRIVATE_DATA->mutex);
	return NULL;
}

static void *batch_finished(indigo_device *device) {
	pthread_mutex_lock(&DEVICE_PRIVATE_DATA->mutex);
	if (DEVICE_PRIVATE_DATA->session_open) {
		DEVICE_PRIVATE_DATA->session_open = false;
		save_stack(device);
		// frames taken between batches (focus, framing) stay out of the session
		point_camera(device, AGENT_STACKER_FOLDERS_ROOT_ITEM->text.value, "");
		update_session(device);
		scan_sessions(device);
	}
	pthread_mutex_unlock(&DEVICE_PRIVATE_DATA->mutex);
	return NULL;
}

/** Moves the open session to the folder of a new target. Called with the mutex held. */
static void retarget(indigo_device *device, const char *id, const char *name, const char *source) {
	set_target(device, id, name, source);
	if (!DEVICE_PRIVATE_DATA->session_folder[0]) {
		update_session(device);
		return;
	}
	char folder[PATH_MAX];
	session_folder_for(device, DEVICE_PRIVATE_DATA->night, id, folder, sizeof(folder));
	if (strcmp(folder, DEVICE_PRIVATE_DATA->session_folder)) {
		if (!path_exists(folder) && rename(DEVICE_PRIVATE_DATA->session_folder, folder) == 0) {
			INDIGO_DRIVER_DEBUG(DRIVER_NAME, "Renamed %s to %s", DEVICE_PRIVATE_DATA->session_folder, folder);
		} else {
			// the target has a folder tonight already: move the frames in, keep its older stack aside
			indigo_uni_mkdir(folder);
			char **files = NULL;
			int count = indigo_uni_scandir(DEVICE_PRIVATE_DATA->session_folder, &files, is_visible);
			char suffix[32];
			time_t now = time(NULL);
			struct tm local;
			localtime_r(&now, &local);
			strftime(suffix, sizeof(suffix), "%H%M%S", &local);
			for (int i = 0; i < count; i++) {
				char from[PATH_MAX], to[PATH_MAX];
				join_path(from, sizeof(from), DEVICE_PRIVATE_DATA->session_folder, files[i]);
				join_path(to, sizeof(to), folder, files[i]);
				if (path_exists(to) && (!strcmp(files[i], "stack.fits") || !strcmp(files[i], "stack.jpg"))) {
					char kept[PATH_MAX], kept_name[64];
					const char *dot = strrchr(files[i], '.');
					snprintf(kept_name, sizeof(kept_name), "stack-%s%s", suffix, dot ? dot : "");
					join_path(kept, sizeof(kept), folder, kept_name);
					rename(to, kept);
				}
				rename(from, to);
				free(files[i]);
			}
			if (files) {
				free(files);
			}
			indigo_uni_remove(DEVICE_PRIVATE_DATA->session_folder);
		}
		COPY_STRING(DEVICE_PRIVATE_DATA->session_folder, folder);
		COPY_STRING(DEVICE_PRIVATE_DATA->stack_folder, folder);
		if (DEVICE_PRIVATE_DATA->session_open) {
			point_camera(device, folder, id);
		}
	}
	write_summary(device);
	update_session(device);
	indigo_send_message(device, NULL, "Target: %s%s%s", id, name[0] ? ", " : "", name);
}

static void *solved(indigo_device *device) {
	pthread_mutex_lock(&DEVICE_PRIVATE_DATA->mutex);
	char id[INDIGO_VALUE_SIZE], name[INDIGO_VALUE_SIZE];
	if (identify_target(DEVICE_PRIVATE_DATA->wcs_ra, DEVICE_PRIVATE_DATA->wcs_dec, DEVICE_PRIVATE_DATA->wcs_width, DEVICE_PRIVATE_DATA->wcs_height, id, sizeof(id), name, sizeof(name))) {
		bool manual = !strcmp(AGENT_STACKER_SESSION_SOURCE_ITEM->text.value, SOURCE_MANUAL);
		bool requested = DEVICE_PRIVATE_DATA->solve_pending;
		DEVICE_PRIVATE_DATA->solve_pending = false;
		if (requested && !DEVICE_PRIVATE_DATA->session_open && !AGENT_STACKER_TARGET_ID_ITEM->text.value[0]) {
			// the batch ended before the solution of its frame came back
			retarget(device, id, name, SOURCE_CATALOG);
			scan_sessions(device);
		} else if (DEVICE_PRIVATE_DATA->session_open) {
			if (!manual && strcmp(id, AGENT_STACKER_TARGET_ID_ITEM->text.value)) {
				retarget(device, id, name, SOURCE_CATALOG);
			}
		} else if (!manual || strcmp(id, AGENT_STACKER_TARGET_ID_ITEM->text.value)) {
			// between batches the target shows what the scope points at, for the next session
			set_target(device, id, name, SOURCE_CATALOG);
			update_session(device);
		}
	}
	pthread_mutex_unlock(&DEVICE_PRIVATE_DATA->mutex);
	return NULL;
}

// -------------------------------------------------------------------------------- frames

/** Asks a plate solver to solve a frame of a session whose target is still unknown. */
static void request_solve(indigo_device *device, const stacker_image *image) {
	if (!DEVICE_PRIVATE_DATA->solver[0] || indigo_monotonic_time() - DEVICE_PRIVATE_DATA->solve_requested < 60) {
		return;
	}
	void *raw = NULL;
	long size = 0;
	if (stacker_luminance_raw(image, &raw, &size)) {
		DEVICE_PRIVATE_DATA->solve_requested = indigo_monotonic_time();
		DEVICE_PRIVATE_DATA->solve_pending = true;
		indigo_change_blob_property_1(FILTER_DEVICE_CONTEXT->client, DEVICE_PRIVATE_DATA->solver, AGENT_PLATESOLVER_IMAGE_PROPERTY_NAME, AGENT_PLATESOLVER_IMAGE_ITEM_NAME, raw, size, ".raw", "");
		free(raw);
	}
}

static void reject(indigo_device *device, const char *format, ...) {
	char message[INDIGO_VALUE_SIZE];
	va_list args;
	va_start(args, format);
	vsnprintf(message, sizeof(message), format, args);
	va_end(args);
	DEVICE_PRIVATE_DATA->rejected++;
	update_stats(device, INDIGO_ALERT_STATE, message);
	write_summary(device);
}

static void *process_frame(frame_task *task) {
	indigo_device *device = task->device;
	if (task->data == NULL) {
		bool loaded = task->path[0] ? read_file(task->path, &task->data, &task->size) : false;
		if (!loaded && task->path[0] && DEVICE_PRIVATE_DATA->session_folder[0]) {
			// the session folder may have been renamed since the camera saved the frame
			char moved[PATH_MAX];
			join_path(moved, sizeof(moved), DEVICE_PRIVATE_DATA->session_folder, indigo_uni_basename(task->path));
			loaded = read_file(moved, &task->data, &task->size);
		}
		if (!loaded && task->url[0]) {
			char format[INDIGO_NAME_SIZE];
			loaded = indigo_download_blob(task->url, &task->data, &task->size, format);
		}
		if (!loaded) {
			indigo_send_message(device, NULL, "Can't read the frame %s", task->path[0] ? task->path : task->url);
			free(task);
			return NULL;
		}
	}
	pthread_mutex_lock(&DEVICE_PRIVATE_DATA->mutex);
	double start = indigo_monotonic_time();
	AGENT_STACKER_STATS_PROPERTY->state = INDIGO_BUSY_STATE;
	indigo_update_property(device, AGENT_STACKER_STATS_PROPERTY, NULL);
	if (!DEVICE_PRIVATE_DATA->session_folder[0]) {
		// loaded mid-batch: open the session now
		pthread_mutex_unlock(&DEVICE_PRIVATE_DATA->mutex);
		batch_started(device);
		pthread_mutex_lock(&DEVICE_PRIVATE_DATA->mutex);
	}
	int bin = (int)AGENT_STACKER_SETTINGS_BIN_ITEM->number.value;
	stacker_image image = { 0 };
	char message[INDIGO_VALUE_SIZE];
	if (!stacker_decode(task->data, task->size, bin, &image, message, sizeof(message))) {
		reject(device, "Frame not stacked: %s", message);
		goto done;
	}
	stacker_star stars[STACKER_MAX_STARS];
	int star_count = stacker_find_stars(&image, stars, STACKER_MAX_STARS);
	AGENT_STACKER_STATS_STARS_ITEM->number.value = star_count;
	if (star_count < AGENT_STACKER_SETTINGS_MIN_STARS_ITEM->number.value) {
		reject(device, "Frame not stacked: %d stars found", star_count);
		goto done;
	}
	stacker_stack *stack = &DEVICE_PRIVATE_DATA->stack;
	if (stack->sum && (stack->width != image.width || stack->height != image.height || stack->channels != image.channels)) {
		// binning or camera changed: the old stack can't take this frame
		save_stack(device);
		stacker_free_stack(stack);
		DEVICE_PRIVATE_DATA->exposure_total = 0;
	}
	if (stack->sum == NULL) {
		stacker_start(stack, &image, stars, star_count);
		AGENT_STACKER_STATS_MATCHED_ITEM->number.value = star_count;
		AGENT_STACKER_STATS_SHIFT_X_ITEM->number.value = AGENT_STACKER_STATS_SHIFT_Y_ITEM->number.value = AGENT_STACKER_STATS_ROTATION_ITEM->number.value = AGENT_STACKER_STATS_RMS_ITEM->number.value = 0;
	} else {
		stacker_transform transform;
		if (!stacker_match(stack->stars, stack->star_count, stars, star_count, &transform)) {
			if (DEVICE_PRIVATE_DATA->batch_frames == 0 && DEVICE_PRIVATE_DATA->session_open && strcmp(AGENT_STACKER_SESSION_SOURCE_ITEM->text.value, SOURCE_CATALOG) && strcmp(AGENT_STACKER_SESSION_SOURCE_ITEM->text.value, SOURCE_MANUAL)) {
				// the first frame of a batch that doesn't fit the previous target's stack: the scope moved
				char unknown[PATH_MAX], previous[PATH_MAX];
				COPY_STRING(previous, DEVICE_PRIVATE_DATA->session_folder);
				session_folder_for(device, DEVICE_PRIVATE_DATA->night, "", unknown, sizeof(unknown));
				indigo_uni_mkdir(unknown);
				if (task->path[0]) {
					char to[PATH_MAX];
					join_path(to, sizeof(to), unknown, indigo_uni_basename(task->path));
					rename(task->path, to);
				}
				COPY_STRING(DEVICE_PRIVATE_DATA->session_folder, unknown);
				COPY_STRING(DEVICE_PRIVATE_DATA->stack_folder, unknown);
				set_target(device, "", "", SOURCE_NONE);
				point_camera(device, unknown, "");
				update_session(device);
				stacker_free_stack(stack);
				DEVICE_PRIVATE_DATA->exposure_total = 0;
				DEVICE_PRIVATE_DATA->rejected = 0;
				stacker_start(stack, &image, stars, star_count);
				indigo_send_message(device, NULL, "The field differs from %s: new session, target unknown until the next plate solution", previous);
			} else {
				reject(device, "Frame not stacked: it doesn't match the reference frame");
				goto done;
			}
		} else {
			stacker_add(stack, &image, &transform);
			AGENT_STACKER_STATS_MATCHED_ITEM->number.value = transform.matched;
			AGENT_STACKER_STATS_SHIFT_X_ITEM->number.value = transform.dx * bin;
			AGENT_STACKER_STATS_SHIFT_Y_ITEM->number.value = transform.dy * bin;
			AGENT_STACKER_STATS_ROTATION_ITEM->number.value = atan2(transform.sin_a, transform.cos_a) * RAD2DEG;
			AGENT_STACKER_STATS_RMS_ITEM->number.value = transform.rms * bin;
		}
	}
	DEVICE_PRIVATE_DATA->batch_frames++;
	DEVICE_PRIVATE_DATA->unsaved_frames++;
	DEVICE_PRIVATE_DATA->exposure_total += task->exposure;
	publish_stack(device);
	if (DEVICE_PRIVATE_DATA->session_open && !AGENT_STACKER_TARGET_ID_ITEM->text.value[0]) {
		request_solve(device, &image);
	}
	if (DEVICE_PRIVATE_DATA->unsaved_frames >= AGENT_STACKER_SETTINGS_SAVE_INTERVAL_ITEM->number.value || !DEVICE_PRIVATE_DATA->batch_running) {
		save_stack(device);
	} else {
		write_summary(device);
	}
	AGENT_STACKER_STATS_TIME_ITEM->number.value = indigo_monotonic_time() - start;
	update_stats(device, INDIGO_OK_STATE, NULL);
done:
	stacker_free_image(&image);
	pthread_mutex_unlock(&DEVICE_PRIVATE_DATA->mutex);
	free(task->data);
	free(task);
	return NULL;
}

static void *reset_stack(indigo_device *device) {
	pthread_mutex_lock(&DEVICE_PRIVATE_DATA->mutex);
	if (DEVICE_PRIVATE_DATA->session_folder[0]) {
		// keep what was stacked so far next to the new stack
		char path[PATH_MAX], kept[PATH_MAX], name[64];
		time_t now = time(NULL);
		struct tm local;
		localtime_r(&now, &local);
		strftime(name, sizeof(name), "stack-%H%M%S.fits", &local);
		join_path(path, sizeof(path), DEVICE_PRIVATE_DATA->session_folder, "stack.fits");
		join_path(kept, sizeof(kept), DEVICE_PRIVATE_DATA->session_folder, name);
		if (path_exists(path)) {
			rename(path, kept);
		}
	}
	stacker_free_stack(&DEVICE_PRIVATE_DATA->stack);
	DEVICE_PRIVATE_DATA->exposure_total = 0;
	DEVICE_PRIVATE_DATA->rejected = 0;
	DEVICE_PRIVATE_DATA->batch_frames = 0;
	DEVICE_PRIVATE_DATA->unsaved_frames = 0;
	write_summary(device);
	AGENT_STACKER_RESET_ITEM->sw.value = false;
	AGENT_STACKER_RESET_PROPERTY->state = INDIGO_OK_STATE;
	indigo_update_property(device, AGENT_STACKER_RESET_PROPERTY, NULL);
	update_stats(device, INDIGO_OK_STATE, "Stack cleared, the next frame starts a new one");
	pthread_mutex_unlock(&DEVICE_PRIVATE_DATA->mutex);
	return NULL;
}

static void *manual_target(indigo_device *device) {
	pthread_mutex_lock(&DEVICE_PRIVATE_DATA->mutex);
	char id[INDIGO_VALUE_SIZE], name[INDIGO_VALUE_SIZE];
	INDIGO_COPY_VALUE(id, AGENT_STACKER_TARGET_ID_ITEM->text.value);
	INDIGO_COPY_VALUE(name, AGENT_STACKER_TARGET_NAME_ITEM->text.value);
	retarget(device, id, name, id[0] ? SOURCE_MANUAL : SOURCE_NONE);
	if (!DEVICE_PRIVATE_DATA->session_open) {
		scan_sessions(device);
	}
	pthread_mutex_unlock(&DEVICE_PRIVATE_DATA->mutex);
	return NULL;
}

static void *load_session_image(indigo_device *device) {
	pthread_mutex_lock(&DEVICE_PRIVATE_DATA->mutex);
	const char *selected = NULL;
	for (int i = 0; i < AGENT_STACKER_SESSIONS_PROPERTY->count; i++) {
		if (AGENT_STACKER_SESSIONS_PROPERTY->items[i].sw.value) {
			selected = AGENT_STACKER_SESSIONS_PROPERTY->items[i].name;
		}
	}
	void *data = NULL;
	long size = 0;
	if (selected) {
		char folder[PATH_MAX], path[PATH_MAX];
		join_path(folder, sizeof(folder), AGENT_STACKER_FOLDERS_ROOT_ITEM->text.value, selected);
		join_path(path, sizeof(path), folder, "stack.jpg");
		if (read_file(path, &data, &size)) {
			publish_blob(AGENT_STACKER_SESSION_IMAGE_PROPERTY, &DEVICE_PRIVATE_DATA->session_image, &DEVICE_PRIVATE_DATA->session_image_size, data, size);
			indigo_update_property(device, AGENT_STACKER_SESSION_IMAGE_PROPERTY, NULL);
			free(data);
			AGENT_STACKER_SESSIONS_PROPERTY->state = INDIGO_OK_STATE;
		} else {
			AGENT_STACKER_SESSIONS_PROPERTY->state = INDIGO_ALERT_STATE;
		}
	}
	indigo_update_property(device, AGENT_STACKER_SESSIONS_PROPERTY, selected && AGENT_STACKER_SESSIONS_PROPERTY->state == INDIGO_ALERT_STATE ? "This session has no stacked image" : NULL);
	pthread_mutex_unlock(&DEVICE_PRIVATE_DATA->mutex);
	return NULL;
}

static void *restore_latest(indigo_device *device) {
	pthread_mutex_lock(&DEVICE_PRIVATE_DATA->mutex);
	scan_sessions(device);
	if (AGENT_STACKER_SESSIONS_PROPERTY->count > 0 && !DEVICE_PRIVATE_DATA->session_open) {
		// after a restart the dashboard shows the latest stack until the next batch
		const char *latest = AGENT_STACKER_SESSIONS_PROPERTY->items[0].name;
		char folder[PATH_MAX], path[PATH_MAX];
		join_path(folder, sizeof(folder), AGENT_STACKER_FOLDERS_ROOT_ITEM->text.value, latest);
		join_path(path, sizeof(path), folder, "stack.jpg");
		session_summary summary;
		void *data = NULL;
		long size = 0;
		if (read_summary(folder, &summary) && read_file(path, &data, &size)) {
			snprintf(DEVICE_PRIVATE_DATA->night, sizeof(DEVICE_PRIVATE_DATA->night), "%.10s", latest);
			COPY_STRING(DEVICE_PRIVATE_DATA->session_folder, folder);
			set_target(device, summary.id, summary.name, summary.source);
			DEVICE_PRIVATE_DATA->rejected = summary.rejected;
			DEVICE_PRIVATE_DATA->exposure_total = summary.exposure;
			AGENT_STACKER_STATS_FRAMES_ITEM->number.value = summary.frames;
			AGENT_STACKER_STATS_REJECTED_ITEM->number.value = summary.rejected;
			AGENT_STACKER_STATS_EXPOSURE_ITEM->number.value = summary.exposure;
			indigo_update_property(device, AGENT_STACKER_STATS_PROPERTY, NULL);
			publish_blob(AGENT_STACKER_IMAGE_PROPERTY, &DEVICE_PRIVATE_DATA->image, &DEVICE_PRIVATE_DATA->image_size, data, size);
			indigo_update_property(device, AGENT_STACKER_IMAGE_PROPERTY, NULL);
			update_session(device);
			free(data);
		}
	}
	pthread_mutex_unlock(&DEVICE_PRIVATE_DATA->mutex);
	return NULL;
}

// -------------------------------------------------------------------------------- INDIGO agent device implementation

static bool validate_related_agent(indigo_device *device, indigo_property *info_property, int mask) {
	return !strncmp(info_property->device, IMAGER_AGENT_PREFIX, strlen(IMAGER_AGENT_PREFIX));
}

static void save_config(indigo_device *device) {
	if (pthread_mutex_trylock(&DEVICE_CONTEXT->config_mutex) == 0) {
		pthread_mutex_unlock(&DEVICE_CONTEXT->config_mutex);
		indigo_save_property(device, NULL, AGENT_STACKER_STACKING_PROPERTY);
		indigo_save_property(device, NULL, AGENT_STACKER_SETTINGS_PROPERTY);
		indigo_save_property(device, NULL, AGENT_STACKER_ORGANIZE_PROPERTY);
		indigo_save_property(device, NULL, AGENT_STACKER_FOLDERS_PROPERTY);
		if (DEVICE_CONTEXT->property_save_file_handle != NULL) {
			CONFIG_PROPERTY->state = INDIGO_OK_STATE;
			indigo_uni_close(&DEVICE_CONTEXT->property_save_file_handle);
		} else {
			CONFIG_PROPERTY->state = INDIGO_ALERT_STATE;
		}
		CONFIG_SAVE_ITEM->sw.value = false;
		indigo_update_property(device, CONFIG_PROPERTY, NULL);
	}
}

static indigo_result agent_enumerate_properties(indigo_device *device, indigo_client *client, indigo_property *property);

static indigo_result agent_device_attach(indigo_device *device) {
	assert(device != NULL);
	if (indigo_filter_device_attach(device, DRIVER_NAME, DRIVER_VERSION, INDIGO_INTERFACE_AGENT) == INDIGO_OK) {
		FILTER_DEVICE_CONTEXT->validate_related_agent = validate_related_agent;
		FILTER_RELATED_AGENT_LIST_PROPERTY->hidden = false;
		CONNECTION_PROPERTY->hidden = true;
		PROFILE_PROPERTY->hidden = true;
		// -------------------------------------------------------------------------------- AGENT_STACKER_STACKING
		AGENT_STACKER_STACKING_PROPERTY = indigo_init_switch_property(NULL, device->name, AGENT_STACKER_STACKING_PROPERTY_NAME, STACKER_MAIN_GROUP, "Live stacking", INDIGO_OK_STATE, INDIGO_RW_PERM, INDIGO_ONE_OF_MANY_RULE, 2);
		if (AGENT_STACKER_STACKING_PROPERTY == NULL) {
			return INDIGO_FAILED;
		}
		indigo_init_switch_item(AGENT_STACKER_STACKING_ENABLED_ITEM, AGENT_STACKER_STACKING_ENABLED_ITEM_NAME, "Stack the light frames of every batch", true);
		indigo_init_switch_item(AGENT_STACKER_STACKING_DISABLED_ITEM, AGENT_STACKER_STACKING_DISABLED_ITEM_NAME, "Off", false);
		// -------------------------------------------------------------------------------- AGENT_STACKER_SETTINGS
		AGENT_STACKER_SETTINGS_PROPERTY = indigo_init_number_property(NULL, device->name, AGENT_STACKER_SETTINGS_PROPERTY_NAME, STACKER_MAIN_GROUP, "Settings", INDIGO_OK_STATE, INDIGO_RW_PERM, 4);
		if (AGENT_STACKER_SETTINGS_PROPERTY == NULL) {
			return INDIGO_FAILED;
		}
		indigo_init_number_item(AGENT_STACKER_SETTINGS_BIN_ITEM, AGENT_STACKER_SETTINGS_BIN_ITEM_NAME, "Binning (colour frames: even)", 1, 8, 1, 2);
		indigo_init_number_item(AGENT_STACKER_SETTINGS_MIN_STARS_ITEM, AGENT_STACKER_SETTINGS_MIN_STARS_ITEM_NAME, "Minimum stars per frame", 4, 100, 1, 8);
		indigo_init_number_item(AGENT_STACKER_SETTINGS_PREVIEW_SIZE_ITEM, AGENT_STACKER_SETTINGS_PREVIEW_SIZE_ITEM_NAME, "Preview size, long side (px, 0 = full)", 0, 8192, 256, 2048);
		indigo_init_number_item(AGENT_STACKER_SETTINGS_SAVE_INTERVAL_ITEM, AGENT_STACKER_SETTINGS_SAVE_INTERVAL_ITEM_NAME, "Save the FITS stack every (frames)", 1, 100, 1, 5);
		// -------------------------------------------------------------------------------- AGENT_STACKER_ORGANIZE
		AGENT_STACKER_ORGANIZE_PROPERTY = indigo_init_switch_property(NULL, device->name, AGENT_STACKER_ORGANIZE_PROPERTY_NAME, STACKER_SESSION_GROUP, "Folders per night and target", INDIGO_OK_STATE, INDIGO_RW_PERM, INDIGO_ONE_OF_MANY_RULE, 2);
		if (AGENT_STACKER_ORGANIZE_PROPERTY == NULL) {
			return INDIGO_FAILED;
		}
		indigo_init_switch_item(AGENT_STACKER_ORGANIZE_ENABLED_ITEM, AGENT_STACKER_ORGANIZE_ENABLED_ITEM_NAME, "Save frames in ROOT/night/target", true);
		indigo_init_switch_item(AGENT_STACKER_ORGANIZE_DISABLED_ITEM, AGENT_STACKER_ORGANIZE_DISABLED_ITEM_NAME, "Leave the camera folder alone", false);
		// -------------------------------------------------------------------------------- AGENT_STACKER_FOLDERS
		AGENT_STACKER_FOLDERS_PROPERTY = indigo_init_text_property(NULL, device->name, AGENT_STACKER_FOLDERS_PROPERTY_NAME, STACKER_SESSION_GROUP, "Sessions folder", INDIGO_OK_STATE, INDIGO_RW_PERM, 1);
		if (AGENT_STACKER_FOLDERS_PROPERTY == NULL) {
			return INDIGO_FAILED;
		}
		indigo_init_text_item(AGENT_STACKER_FOLDERS_ROOT_ITEM, AGENT_STACKER_FOLDERS_ROOT_ITEM_NAME, "Root (empty: the camera folder)", "");
		// -------------------------------------------------------------------------------- AGENT_STACKER_TARGET
		AGENT_STACKER_TARGET_PROPERTY = indigo_init_text_property(NULL, device->name, AGENT_STACKER_TARGET_PROPERTY_NAME, STACKER_SESSION_GROUP, "Target", INDIGO_OK_STATE, INDIGO_RW_PERM, 2);
		if (AGENT_STACKER_TARGET_PROPERTY == NULL) {
			return INDIGO_FAILED;
		}
		indigo_init_text_item(AGENT_STACKER_TARGET_ID_ITEM, AGENT_STACKER_TARGET_ID_ITEM_NAME, "Designation", "");
		indigo_init_text_item(AGENT_STACKER_TARGET_NAME_ITEM, AGENT_STACKER_TARGET_NAME_ITEM_NAME, "Name", "");
		// -------------------------------------------------------------------------------- AGENT_STACKER_SESSION
		AGENT_STACKER_SESSION_PROPERTY = indigo_init_text_property(NULL, device->name, AGENT_STACKER_SESSION_PROPERTY_NAME, STACKER_SESSION_GROUP, "Current session", INDIGO_OK_STATE, INDIGO_RO_PERM, 3);
		if (AGENT_STACKER_SESSION_PROPERTY == NULL) {
			return INDIGO_FAILED;
		}
		indigo_init_text_item(AGENT_STACKER_SESSION_NIGHT_ITEM, AGENT_STACKER_SESSION_NIGHT_ITEM_NAME, "Night", "");
		indigo_init_text_item(AGENT_STACKER_SESSION_FOLDER_ITEM, AGENT_STACKER_SESSION_FOLDER_ITEM_NAME, "Folder", "");
		indigo_init_text_item(AGENT_STACKER_SESSION_SOURCE_ITEM, AGENT_STACKER_SESSION_SOURCE_ITEM_NAME, "Target from (catalog, manual, previous)", "");
		// -------------------------------------------------------------------------------- AGENT_STACKER_STATS
		AGENT_STACKER_STATS_PROPERTY = indigo_init_number_property(NULL, device->name, AGENT_STACKER_STATS_PROPERTY_NAME, STACKER_MAIN_GROUP, "Statistics", INDIGO_OK_STATE, INDIGO_RO_PERM, 10);
		if (AGENT_STACKER_STATS_PROPERTY == NULL) {
			return INDIGO_FAILED;
		}
		indigo_init_number_item(AGENT_STACKER_STATS_FRAMES_ITEM, AGENT_STACKER_STATS_FRAMES_ITEM_NAME, "Frames stacked", 0, 100000, 1, 0);
		indigo_init_number_item(AGENT_STACKER_STATS_REJECTED_ITEM, AGENT_STACKER_STATS_REJECTED_ITEM_NAME, "Frames rejected", 0, 100000, 1, 0);
		indigo_init_number_item(AGENT_STACKER_STATS_EXPOSURE_ITEM, AGENT_STACKER_STATS_EXPOSURE_ITEM_NAME, "Integration (s)", 0, 1e7, 1, 0);
		indigo_init_number_item(AGENT_STACKER_STATS_STARS_ITEM, AGENT_STACKER_STATS_STARS_ITEM_NAME, "Stars in the last frame", 0, STACKER_MAX_STARS, 1, 0);
		indigo_init_number_item(AGENT_STACKER_STATS_MATCHED_ITEM, AGENT_STACKER_STATS_MATCHED_ITEM_NAME, "Stars matched", 0, STACKER_MAX_STARS, 1, 0);
		indigo_init_number_item(AGENT_STACKER_STATS_SHIFT_X_ITEM, AGENT_STACKER_STATS_SHIFT_X_ITEM_NAME, "Shift X (px)", -100000, 100000, 0, 0);
		indigo_init_number_item(AGENT_STACKER_STATS_SHIFT_Y_ITEM, AGENT_STACKER_STATS_SHIFT_Y_ITEM_NAME, "Shift Y (px)", -100000, 100000, 0, 0);
		indigo_init_number_item(AGENT_STACKER_STATS_ROTATION_ITEM, AGENT_STACKER_STATS_ROTATION_ITEM_NAME, "Rotation (°)", -180, 180, 0, 0);
		indigo_init_number_item(AGENT_STACKER_STATS_RMS_ITEM, AGENT_STACKER_STATS_RMS_ITEM_NAME, "Alignment residual (px)", 0, 1000, 0, 0);
		indigo_init_number_item(AGENT_STACKER_STATS_TIME_ITEM, AGENT_STACKER_STATS_TIME_ITEM_NAME, "Processing time (s)", 0, 1000, 0, 0);
		strcpy(AGENT_STACKER_STATS_SHIFT_X_ITEM->number.format, "%.1f");
		strcpy(AGENT_STACKER_STATS_SHIFT_Y_ITEM->number.format, "%.1f");
		strcpy(AGENT_STACKER_STATS_ROTATION_ITEM->number.format, "%.3f");
		strcpy(AGENT_STACKER_STATS_RMS_ITEM->number.format, "%.2f");
		strcpy(AGENT_STACKER_STATS_TIME_ITEM->number.format, "%.2f");
		// -------------------------------------------------------------------------------- AGENT_STACKER_IMAGE
		AGENT_STACKER_IMAGE_PROPERTY = indigo_init_blob_property(NULL, device->name, AGENT_STACKER_IMAGE_PROPERTY_NAME, STACKER_MAIN_GROUP, "Stacked image", INDIGO_OK_STATE, 1);
		if (AGENT_STACKER_IMAGE_PROPERTY == NULL) {
			return INDIGO_FAILED;
		}
		indigo_init_blob_item(AGENT_STACKER_IMAGE_ITEM, AGENT_STACKER_IMAGE_ITEM_NAME, "Stacked image (JPEG)");
		// -------------------------------------------------------------------------------- AGENT_STACKER_RESET
		AGENT_STACKER_RESET_PROPERTY = indigo_init_switch_property(NULL, device->name, AGENT_STACKER_RESET_PROPERTY_NAME, STACKER_MAIN_GROUP, "Reset", INDIGO_OK_STATE, INDIGO_RW_PERM, INDIGO_AT_MOST_ONE_RULE, 1);
		if (AGENT_STACKER_RESET_PROPERTY == NULL) {
			return INDIGO_FAILED;
		}
		indigo_init_switch_item(AGENT_STACKER_RESET_ITEM, AGENT_STACKER_RESET_ITEM_NAME, "Start a new stack", false);
		// -------------------------------------------------------------------------------- AGENT_STACKER_SESSIONS
		AGENT_STACKER_SESSIONS_PROPERTY = indigo_init_switch_property(NULL, device->name, AGENT_STACKER_SESSIONS_PROPERTY_NAME, STACKER_SESSION_GROUP, "Sessions", INDIGO_OK_STATE, INDIGO_RW_PERM, INDIGO_AT_MOST_ONE_RULE, MAX_SESSIONS);
		if (AGENT_STACKER_SESSIONS_PROPERTY == NULL) {
			return INDIGO_FAILED;
		}
		AGENT_STACKER_SESSIONS_PROPERTY->count = 0;
		// -------------------------------------------------------------------------------- AGENT_STACKER_SESSION_IMAGE
		AGENT_STACKER_SESSION_IMAGE_PROPERTY = indigo_init_blob_property(NULL, device->name, AGENT_STACKER_SESSION_IMAGE_PROPERTY_NAME, STACKER_SESSION_GROUP, "Session image", INDIGO_OK_STATE, 1);
		if (AGENT_STACKER_SESSION_IMAGE_PROPERTY == NULL) {
			return INDIGO_FAILED;
		}
		indigo_init_blob_item(AGENT_STACKER_SESSION_IMAGE_ITEM, AGENT_STACKER_SESSION_IMAGE_ITEM_NAME, "Stack of the selected session (JPEG)");
		// --------------------------------------------------------------------------------
		pthread_mutex_init(&DEVICE_PRIVATE_DATA->mutex, NULL);
		indigo_load_properties(device, false);
		INDIGO_DEVICE_ATTACH_LOG(DRIVER_NAME, device->name);
		agent_enumerate_properties(device, NULL, NULL);
		indigo_async((void *(*)(void *))restore_latest, device);
		return INDIGO_OK;
	}
	return INDIGO_FAILED;
}

static indigo_result agent_enumerate_properties(indigo_device *device, indigo_client *client, indigo_property *property) {
	if (client != NULL && client == FILTER_DEVICE_CONTEXT->client) {
		return INDIGO_OK;
	}
	INDIGO_DEFINE_MATCHING_PROPERTY(AGENT_STACKER_STACKING_PROPERTY);
	INDIGO_DEFINE_MATCHING_PROPERTY(AGENT_STACKER_SETTINGS_PROPERTY);
	INDIGO_DEFINE_MATCHING_PROPERTY(AGENT_STACKER_ORGANIZE_PROPERTY);
	INDIGO_DEFINE_MATCHING_PROPERTY(AGENT_STACKER_FOLDERS_PROPERTY);
	INDIGO_DEFINE_MATCHING_PROPERTY(AGENT_STACKER_TARGET_PROPERTY);
	INDIGO_DEFINE_MATCHING_PROPERTY(AGENT_STACKER_SESSION_PROPERTY);
	INDIGO_DEFINE_MATCHING_PROPERTY(AGENT_STACKER_STATS_PROPERTY);
	INDIGO_DEFINE_MATCHING_PROPERTY(AGENT_STACKER_IMAGE_PROPERTY);
	INDIGO_DEFINE_MATCHING_PROPERTY(AGENT_STACKER_RESET_PROPERTY);
	INDIGO_DEFINE_MATCHING_PROPERTY(AGENT_STACKER_SESSIONS_PROPERTY);
	INDIGO_DEFINE_MATCHING_PROPERTY(AGENT_STACKER_SESSION_IMAGE_PROPERTY);
	return indigo_filter_enumerate_properties(device, client, property);
}

static indigo_result agent_change_property(indigo_device *device, indigo_client *client, indigo_property *property) {
	assert(device != NULL);
	assert(DEVICE_CONTEXT != NULL);
	assert(property != NULL);
	if (client == FILTER_DEVICE_CONTEXT->client) {
		return INDIGO_OK;
	}
	if (indigo_property_match_changeable(AGENT_STACKER_STACKING_PROPERTY, property)) {
		// -------------------------------------------------------------------------------- AGENT_STACKER_STACKING
		indigo_property_copy_values(AGENT_STACKER_STACKING_PROPERTY, property, false);
		AGENT_STACKER_STACKING_PROPERTY->state = INDIGO_OK_STATE;
		save_config(device);
		indigo_update_property(device, AGENT_STACKER_STACKING_PROPERTY, NULL);
		return INDIGO_OK;
	} else if (indigo_property_match_changeable(AGENT_STACKER_SETTINGS_PROPERTY, property)) {
		// -------------------------------------------------------------------------------- AGENT_STACKER_SETTINGS
		indigo_property_copy_values(AGENT_STACKER_SETTINGS_PROPERTY, property, false);
		AGENT_STACKER_SETTINGS_PROPERTY->state = INDIGO_OK_STATE;
		save_config(device);
		indigo_update_property(device, AGENT_STACKER_SETTINGS_PROPERTY, NULL);
		return INDIGO_OK;
	} else if (indigo_property_match_changeable(AGENT_STACKER_ORGANIZE_PROPERTY, property)) {
		// -------------------------------------------------------------------------------- AGENT_STACKER_ORGANIZE
		indigo_property_copy_values(AGENT_STACKER_ORGANIZE_PROPERTY, property, false);
		AGENT_STACKER_ORGANIZE_PROPERTY->state = INDIGO_OK_STATE;
		save_config(device);
		indigo_update_property(device, AGENT_STACKER_ORGANIZE_PROPERTY, NULL);
		return INDIGO_OK;
	} else if (indigo_property_match_changeable(AGENT_STACKER_FOLDERS_PROPERTY, property)) {
		// -------------------------------------------------------------------------------- AGENT_STACKER_FOLDERS
		INDIGO_REJECT_CHANGE_IF(DEVICE_PRIVATE_DATA->session_open, AGENT_STACKER_FOLDERS_PROPERTY, "The folder can't change during a batch");
		indigo_property_copy_values(AGENT_STACKER_FOLDERS_PROPERTY, property, false);
		AGENT_STACKER_FOLDERS_PROPERTY->state = INDIGO_OK_STATE;
		save_config(device);
		indigo_update_property(device, AGENT_STACKER_FOLDERS_PROPERTY, NULL);
		indigo_async((void *(*)(void *))restore_latest, device);
		return INDIGO_OK;
	} else if (indigo_property_match_changeable(AGENT_STACKER_TARGET_PROPERTY, property)) {
		// -------------------------------------------------------------------------------- AGENT_STACKER_TARGET
		indigo_property_copy_values(AGENT_STACKER_TARGET_PROPERTY, property, false);
		AGENT_STACKER_TARGET_PROPERTY->state = INDIGO_BUSY_STATE;
		indigo_update_property(device, AGENT_STACKER_TARGET_PROPERTY, NULL);
		indigo_async((void *(*)(void *))manual_target, device);
		return INDIGO_OK;
	} else if (indigo_property_match_changeable(AGENT_STACKER_RESET_PROPERTY, property)) {
		// -------------------------------------------------------------------------------- AGENT_STACKER_RESET
		indigo_property_copy_values(AGENT_STACKER_RESET_PROPERTY, property, false);
		if (AGENT_STACKER_RESET_ITEM->sw.value) {
			AGENT_STACKER_RESET_PROPERTY->state = INDIGO_BUSY_STATE;
			indigo_update_property(device, AGENT_STACKER_RESET_PROPERTY, NULL);
			indigo_async((void *(*)(void *))reset_stack, device);
		} else {
			indigo_update_property(device, AGENT_STACKER_RESET_PROPERTY, NULL);
		}
		return INDIGO_OK;
	} else if (indigo_property_match_changeable(AGENT_STACKER_SESSIONS_PROPERTY, property)) {
		// -------------------------------------------------------------------------------- AGENT_STACKER_SESSIONS
		indigo_property_copy_values(AGENT_STACKER_SESSIONS_PROPERTY, property, false);
		AGENT_STACKER_SESSIONS_PROPERTY->state = INDIGO_BUSY_STATE;
		indigo_update_property(device, AGENT_STACKER_SESSIONS_PROPERTY, NULL);
		indigo_async((void *(*)(void *))load_session_image, device);
		return INDIGO_OK;
	}
	return indigo_filter_change_property(device, client, property);
}

static indigo_result agent_device_detach(indigo_device *device) {
	assert(device != NULL);
	pthread_mutex_lock(&DEVICE_PRIVATE_DATA->mutex);
	if (DEVICE_PRIVATE_DATA->unsaved_frames > 0) {
		save_stack(device);
	}
	stacker_free_stack(&DEVICE_PRIVATE_DATA->stack);
	pthread_mutex_unlock(&DEVICE_PRIVATE_DATA->mutex);
	indigo_release_property(AGENT_STACKER_STACKING_PROPERTY);
	indigo_release_property(AGENT_STACKER_SETTINGS_PROPERTY);
	indigo_release_property(AGENT_STACKER_ORGANIZE_PROPERTY);
	indigo_release_property(AGENT_STACKER_FOLDERS_PROPERTY);
	indigo_release_property(AGENT_STACKER_TARGET_PROPERTY);
	indigo_release_property(AGENT_STACKER_SESSION_PROPERTY);
	indigo_release_property(AGENT_STACKER_STATS_PROPERTY);
	indigo_release_property(AGENT_STACKER_IMAGE_PROPERTY);
	indigo_release_property(AGENT_STACKER_RESET_PROPERTY);
	indigo_release_property(AGENT_STACKER_SESSIONS_PROPERTY);
	indigo_release_property(AGENT_STACKER_SESSION_IMAGE_PROPERTY);
	indigo_safe_free(DEVICE_PRIVATE_DATA->image);
	indigo_safe_free(DEVICE_PRIVATE_DATA->session_image);
	pthread_mutex_destroy(&DEVICE_PRIVATE_DATA->mutex);
	INDIGO_DEVICE_DETACH_LOG(DRIVER_NAME, device->name);
	return indigo_filter_device_detach(device);
}

// -------------------------------------------------------------------------------- INDIGO agent client implementation

static void snoop(indigo_client *client, indigo_property *property, bool defined) {
	indigo_device *device = FILTER_CLIENT_CONTEXT->device;
	if (defined && !DEVICE_PRIVATE_DATA->solver[0] && !strcmp(property->name, AGENT_PLATESOLVER_IMAGE_PROPERTY_NAME)) {
		INDIGO_COPY_NAME(DEVICE_PRIVATE_DATA->solver, property->device);
		return;
	}
	if (!strcmp(property->name, AGENT_PLATESOLVER_WCS_PROPERTY_NAME)) {
		// any plate solver: the guide scope sees the target as well as the main scope
		if (!defined && property->state == INDIGO_OK_STATE) {
			double ra = 0, dec = 0, epoch = 2000, width = 0, height = 0, scale = 0;
			for (int i = 0; i < property->count; i++) {
				indigo_item *item = property->items + i;
				if (!strcmp(item->name, AGENT_PLATESOLVER_WCS_RA_ITEM_NAME)) {
					ra = item->number.value;
				} else if (!strcmp(item->name, AGENT_PLATESOLVER_WCS_DEC_ITEM_NAME)) {
					dec = item->number.value;
				} else if (!strcmp(item->name, AGENT_PLATESOLVER_WCS_EPOCH_ITEM_NAME)) {
					epoch = item->number.value;
				} else if (!strcmp(item->name, AGENT_PLATESOLVER_WCS_WIDTH_ITEM_NAME)) {
					width = item->number.value;
				} else if (!strcmp(item->name, AGENT_PLATESOLVER_WCS_HEIGHT_ITEM_NAME)) {
					height = item->number.value;
				} else if (!strcmp(item->name, AGENT_PLATESOLVER_WCS_SCALE_ITEM_NAME)) {
					scale = item->number.value;
				}
			}
			if (scale > 0) {
				if (epoch == 0) {
					indigo_jnow_to_j2k(&ra, &dec);
				}
				DEVICE_PRIVATE_DATA->wcs_ra = ra;
				DEVICE_PRIVATE_DATA->wcs_dec = dec;
				DEVICE_PRIVATE_DATA->wcs_width = width;
				DEVICE_PRIVATE_DATA->wcs_height = height;
				DEVICE_PRIVATE_DATA->wcs_time = time(NULL);
				DEVICE_PRIVATE_DATA->wcs_valid = true;
				indigo_async((void *(*)(void *))solved, device);
			}
		}
		return;
	}
	const char *imager = current_imager(device);
	if (imager == NULL || strcmp(property->device, imager)) {
		return;
	}
	if (!strcmp(property->name, AGENT_START_PROCESS_PROPERTY_NAME)) {
		indigo_item *exposure = indigo_get_item(property, AGENT_IMAGER_START_EXPOSURE_ITEM_NAME);
		bool running = property->state == INDIGO_BUSY_STATE && exposure != NULL && exposure->sw.value;
		if (running != DEVICE_PRIVATE_DATA->batch_running) {
			DEVICE_PRIVATE_DATA->batch_running = running;
			if (AGENT_STACKER_STACKING_ENABLED_ITEM->sw.value || !running) {
				indigo_async((void *(*)(void *))(running ? batch_started : batch_finished), device);
			}
		}
	} else if (!strcmp(property->name, CCD_FRAME_TYPE_PROPERTY_NAME)) {
		indigo_item *light = indigo_get_item(property, CCD_FRAME_TYPE_LIGHT_ITEM_NAME);
		DEVICE_PRIVATE_DATA->light_frame = light == NULL || light->sw.value;
	} else if (!strcmp(property->name, CCD_UPLOAD_MODE_PROPERTY_NAME)) {
		indigo_item *upload_client = indigo_get_item(property, CCD_UPLOAD_MODE_CLIENT_ITEM_NAME);
		DEVICE_PRIVATE_DATA->upload_client = upload_client != NULL && upload_client->sw.value;
	} else if (!strcmp(property->name, AGENT_IMAGER_BATCH_PROPERTY_NAME)) {
		indigo_item *exposure = indigo_get_item(property, AGENT_IMAGER_BATCH_EXPOSURE_ITEM_NAME);
		if (exposure) {
			DEVICE_PRIVATE_DATA->batch_exposure = exposure->number.target;
		}
	} else if (!strcmp(property->name, CCD_LOCAL_MODE_PROPERTY_NAME)) {
		indigo_item *dir = indigo_get_item(property, CCD_LOCAL_MODE_DIR_ITEM_NAME);
		if (dir && !DEVICE_PRIVATE_DATA->session_open) {
			COPY_STRING(DEVICE_PRIVATE_DATA->camera_folder, dir->text.value);
		}
	} else if (defined || !DEVICE_PRIVATE_DATA->batch_running || !DEVICE_PRIVATE_DATA->light_frame || !AGENT_STACKER_STACKING_ENABLED_ITEM->sw.value || property->state != INDIGO_OK_STATE) {
		return;
	} else if (!strcmp(property->name, CCD_IMAGE_FILE_PROPERTY_NAME) && !DEVICE_PRIVATE_DATA->upload_client) {
		indigo_item *file = indigo_get_item(property, CCD_IMAGE_FILE_ITEM_NAME);
		if (file && file->text.value[0] && strcmp(file->text.value, DEVICE_PRIVATE_DATA->last_file)) {
			COPY_STRING(DEVICE_PRIVATE_DATA->last_file, file->text.value);
			frame_task *task = indigo_safe_malloc(sizeof(frame_task));
			task->device = device;
			COPY_STRING(task->path, file->text.value);
			task->exposure = DEVICE_PRIVATE_DATA->batch_exposure;
			indigo_async((void *(*)(void *))process_frame, task);
		}
	} else if (!strcmp(property->name, CCD_IMAGE_PROPERTY_NAME) && DEVICE_PRIVATE_DATA->upload_client) {
		indigo_item *image = indigo_get_item(property, CCD_IMAGE_ITEM_NAME);
		if (image && (image->blob.value || image->blob.url[0])) {
			frame_task *task = indigo_safe_malloc(sizeof(frame_task));
			task->device = device;
			if (image->blob.value) {
				task->data = indigo_safe_malloc_copy(image->blob.size, image->blob.value);
				task->size = image->blob.size;
			} else {
				INDIGO_COPY_VALUE(task->url, image->blob.url);
			}
			task->exposure = DEVICE_PRIVATE_DATA->batch_exposure;
			indigo_async((void *(*)(void *))process_frame, task);
		}
	}
}

static indigo_result agent_define_property(indigo_client *client, indigo_device *device, indigo_property *property, const char *message) {
	if (device != FILTER_CLIENT_CONTEXT->device) {
		snoop(client, property, true);
	}
	return indigo_filter_define_property(client, device, property, message);
}

static indigo_result agent_update_property(indigo_client *client, indigo_device *device, indigo_property *property, const char *message) {
	if (device != FILTER_CLIENT_CONTEXT->device) {
		snoop(client, property, false);
	}
	return indigo_filter_update_property(client, device, property, message);
}

// -------------------------------------------------------------------------------- Initialization

static indigo_device *agent_device = NULL;
static indigo_client *agent_client = NULL;

indigo_result indigo_agent_stacker(indigo_driver_action action, indigo_driver_info *info) {
	static indigo_device agent_device_template = INDIGO_DEVICE_INITIALIZER(
		STACKER_AGENT_NAME,
		agent_device_attach,
		agent_enumerate_properties,
		agent_change_property,
		NULL,
		agent_device_detach
	);

	static indigo_client agent_client_template = {
		STACKER_AGENT_NAME, false, NULL, INDIGO_OK, INDIGO_VERSION_CURRENT, NULL,
		indigo_filter_client_attach,
		agent_define_property,
		agent_update_property,
		indigo_filter_delete_property,
		NULL,
		indigo_filter_client_detach
	};

	static indigo_driver_action last_action = INDIGO_DRIVER_SHUTDOWN;

	SET_DRIVER_INFO(info, STACKER_AGENT_NAME, __FUNCTION__, DRIVER_VERSION, false, last_action);

	if (action == last_action) {
		return INDIGO_OK;
	}

	switch(action) {
		case INDIGO_DRIVER_INIT:
			last_action = action;
			void *private_data = indigo_safe_malloc(sizeof(stacker_private_data));
			agent_device = indigo_safe_malloc_copy(sizeof(indigo_device), &agent_device_template);
			agent_device->private_data = private_data;
			indigo_attach_device(agent_device);
			agent_client = indigo_safe_malloc_copy(sizeof(indigo_client), &agent_client_template);
			agent_client->client_context = agent_device->device_context;
			indigo_attach_client(agent_client);
			break;

		case INDIGO_DRIVER_SHUTDOWN:
			last_action = action;
			if (agent_client != NULL) {
				indigo_detach_client(agent_client);
				free(agent_client);
				agent_client = NULL;
			}
			if (agent_device != NULL) {
				indigo_detach_device(agent_device);
				free(agent_device->private_data);
				free(agent_device);
				agent_device = NULL;
			}
			break;

		case INDIGO_DRIVER_INFO:
			break;
	}
	return INDIGO_OK;
}
