#pragma once
#include <sys/time.h>
#include "fake_cam.h"
#define VIDIOC_S_DQBUF_TIMEOUT _IOWR('V', 198, struct timeval)
