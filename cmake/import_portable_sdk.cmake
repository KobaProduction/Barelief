if(BARELIEF_MIR_NATIVE_REFERENCES)
    find_package(PortableDSP "${PROJECT_VERSION}" EXACT CONFIG REQUIRED COMPONENTS MIRReferences)
else()
    find_package(PortableDSP "${PROJECT_VERSION}" EXACT CONFIG REQUIRED OPTIONAL_COMPONENTS MIRReferences)
endif()
if(BARELIEF_VERIFY_SDK_SOURCE AND NOT PortableDSP_BUILD_ID STREQUAL BARELIEF_BUILD_ID)
    message(FATAL_ERROR "PortableDSP source identity differs from this checkout")
endif()
if(DEFINED PORTABLE_DSP_MAX_FFT_SIZE AND NOT PORTABLE_DSP_MAX_FFT_SIZE STREQUAL PortableDSP_FFT_CAPACITY)
    message(FATAL_ERROR "PortableDSP FFT capacity is ${PortableDSP_FFT_CAPACITY}, requested ${PORTABLE_DSP_MAX_FFT_SIZE}")
endif()
if(NOT BUILD_BARELIEF_CORE AND PortableDSP_FFT_CAPACITY LESS 4096)
    message(FATAL_ERROR "Desktop requires an installed PortableDSP with FFT capacity of at least 4096")
endif()
if((PORTABLE_DISABLE_EXCEPTIONS_RTTI AND NOT PortableDSP_DISABLE_EXCEPTIONS_RTTI)
   OR (NOT PORTABLE_DISABLE_EXCEPTIONS_RTTI AND PortableDSP_DISABLE_EXCEPTIONS_RTTI))
    message(FATAL_ERROR "PortableDSP exceptions/RTTI profile differs from this build")
endif()
set(PORTABLE_DSP_MAX_FFT_SIZE "${PortableDSP_FFT_CAPACITY}")
set(DSP_KERNELS_BACKEND "${PortableDSP_BACKEND}")
foreach(target IN ITEMS signal_contracts wled_protocol bdsp_protocol dsp_kernels window_math dsp
    tinycbor_runtime desktop_resampling mir_reference_catalogue mir_aubio_ooura_math mir_xtract_ooura_math
    mir_aubio_ports mir_gist_ports mir_libxtract_ports mir_rubber_band_ports mir_essentia_reference_ports
    rhythm_reference_ports rhythm_reference_peaks rhythm_reference_storage rhythm_probabilistic_reference
    mir_librosa_ports mir_libfmp_ports mir_silvet_ports mir_chordino_ports mir_source_time mir_nnls_math
    desktop_fourier_backend desktop_pffft_backend desktop_soxr_backend
    mir_native_fourier_backend mir_native_pocketfft_service)
    if(TARGET PortableDSP::${target})
        add_library(${target} ALIAS PortableDSP::${target})
    endif()
endforeach()
add_library(BDSP ALIAS BDSP::BDSP)
if(PortableDSP_MIRReferences_FOUND)
    add_library(mir_classical_ports INTERFACE IMPORTED)
    set_property(TARGET mir_classical_ports PROPERTY INTERFACE_LINK_LIBRARIES
        "PortableDSP::mir_aubio_ports;PortableDSP::mir_gist_ports;PortableDSP::mir_libxtract_ports;PortableDSP::mir_rubber_band_ports")
endif()
add_library(portable_dsp INTERFACE)
target_link_libraries(portable_dsp INTERFACE PortableDSP::dsp_kernels)

string(JSON BARELIEF_IDENTITY_JSON SET "${BARELIEF_IDENTITY_JSON}" sdkArtifactSha256
    "\"${PortableDSP_ARTIFACT_SHA256}\"")
set(BARELIEF_LOCAL_SDK_PREFIX "${PortableDSP_PREFIX}" CACHE INTERNAL "Resolved PortableDSP installation")
set(BARELIEF_LOCAL_SDK_INVENTORY "${PortableDSP_ARTIFACT_INVENTORY}" CACHE INTERNAL "Resolved PortableDSP inventory")
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/build-identity.json" CONTENT "${BARELIEF_IDENTITY_JSON}\n" @ONLY)
