/* SPDX-License-Identifier: Apache-2.0 */
#pragma once

#include "face.h"
#include <stdbool.h>
#include <stdint.h>

enum sds_mode
{
    SDS_IDLE,
    SDS_RECORD,
    SDS_PLAY
};
#define SDS_INPUT_SIZE (640u * 480u * 2u)
#define SDS_PANEL_SIZE (480u * 800u * 2u)

int sds_client_init(void);
enum sds_mode sds_requested_mode(void);
int sds_session_open(enum sds_mode mode);
int sds_session_close(int error);
void sds_session_abort(void);
int sds_read_frame(void *input, uint32_t *timeslot);
int sds_write_frame(const void *input, const void *panel, uint32_t timeslot, const struct face_result *result);

#ifdef CONFIG_FACE_DYNAMIC
int sds_client_activate(bool enable);
#endif
