#pragma once
#include <stdint.h>
// All callbacks execute on the calling thread. Each frame is valid only during its callback.
typedef int(__cdecl *ProjectionRunning)(void *);
typedef void(__cdecl *ProjectionFrame)(void *, const uint8_t *, int, int, unsigned);
typedef long(__cdecl *ProjectionCapture)(void *, ProjectionRunning, ProjectionFrame);
