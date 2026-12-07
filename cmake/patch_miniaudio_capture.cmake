# Expose WASAPI loopback metadata from the pinned miniaudio implementation.
# The dependency cache is shared. Only the implementation uses this build copy.
set(miniaudio_capture_source "${miniaudio_SOURCE_DIR}/miniaudio.h")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${miniaudio_capture_source}")
file(READ "${miniaudio_capture_source}" miniaudio_capture_code)
string(REPLACE "\r\n" "\n" miniaudio_capture_code "${miniaudio_capture_code}")

function(barelief_patch_miniaudio anchor replacement)
    string(REPLACE "${anchor}" "" remainder "${miniaudio_capture_code}")
    string(LENGTH "${miniaudio_capture_code}" original_size)
    string(LENGTH "${remainder}" remaining_size)
    string(LENGTH "${anchor}" anchor_size)
    math(EXPR matched_size "${original_size} - ${remaining_size}")
    if(NOT matched_size EQUAL anchor_size)
        message(FATAL_ERROR "Pinned miniaudio WASAPI loopback hook no longer matches")
    endif()
    string(REPLACE "${anchor}" "${replacement}" patched "${miniaudio_capture_code}")
    set(miniaudio_capture_code "${patched}" PARENT_SCOPE)
endfunction()

set(read_start [=[static ma_result ma_device_read__wasapi(ma_device* pDevice, void* pFrames, ma_uint32 frameCount, ma_uint32* pFramesRead)
{
    ma_result result = MA_SUCCESS;
    ma_uint32 totalFramesProcessed = 0;
]=])
barelief_patch_miniaudio("${read_start}" "${read_start}    if (pDevice->type == ma_device_type_loopback) {\n        barelief_wasapi_begin_loopback_read(pDevice->pUserData);\n    }\n")

set(get_buffer [=[            /* First just ask WASAPI for a data buffer. If it's not available, we'll wait for more. */
            hr = ma_IAudioCaptureClient_GetBuffer((ma_IAudioCaptureClient*)pDevice->wasapi.pCaptureClient, (BYTE**)&pDevice->wasapi.pMappedBufferCapture, &pDevice->wasapi.mappedBufferCaptureCap, &flags, NULL, NULL);
            if (hr == S_OK) {
]=])
set(get_loopback_buffer [=[            /* First just ask WASAPI for a data buffer. If it's not available, we'll wait for more. */
            ma_uint64 devicePosition = 0;
            const ma_bool32 isLoopback = pDevice->type == ma_device_type_loopback;
            hr = ma_IAudioCaptureClient_GetBuffer((ma_IAudioCaptureClient*)pDevice->wasapi.pCaptureClient, (BYTE**)&pDevice->wasapi.pMappedBufferCapture, &pDevice->wasapi.mappedBufferCaptureCap, &flags, isLoopback ? &devicePosition : NULL, NULL);
            if (hr == S_OK) {
                if (isLoopback) {
                    barelief_wasapi_loopback_packet(pDevice->pUserData, devicePosition, pDevice->wasapi.mappedBufferCaptureCap,
                        (flags & MA_AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY) != 0, (flags & MA_AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR) == 0);
                }
]=])
barelief_patch_miniaudio("${get_buffer}" "${get_loopback_buffer}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/barelief_miniaudio_wasapi.h"
    CONTENT "${miniaudio_capture_code}")
