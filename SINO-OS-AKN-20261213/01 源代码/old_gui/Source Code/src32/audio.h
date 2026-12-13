#pragma once
#include "types.h"
void audio_init(void);
void audio_release(u32 pid);
int audio_command(u32 pid, u32 op, const void *samples, u32 bytes);
