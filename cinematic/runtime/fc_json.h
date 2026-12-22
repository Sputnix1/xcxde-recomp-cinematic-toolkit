// Freecam sequence files (fc_json.c): JSON with "format": 1, written and read by our own code (no library).
//
//   {"format": 1, "fps": 30, "start": 0, "end": 600,
//    "shots": [{"name": "Shot 1", "look_point": [x, y, z],
//               "channels": {"loc_x": [[f, v, hl_f, hl_v, hr_f, hr_v, interp, htl, htr, ease, const_speed], ...], ...}}],
//    "cuts": [[start, end, shot, offset], ...], "time": [key, ...], "markers": [[frame, "name"], ...]}
#pragma once
#include <stddef.h>

#include "fc_seq.h"

#define FC_JSON_FORMAT 1

int fc_json_save(const FcSeq *s, char **out, size_t *len);   // 0 ok; *out is malloc'd text
// 0 ok. On an error *out is left as it was and err holds a message for the panel.
int fc_json_load(const char *text, size_t len, FcSeq *out, char *err, size_t errcap);
