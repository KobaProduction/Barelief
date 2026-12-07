#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
void barelief_wasapi_begin_loopback_read(void* source);
void barelief_wasapi_loopback_packet(void* source, uint64_t position, uint32_t count,
                                    int discontinuity, int position_valid);
#ifdef __cplusplus
}
#endif
