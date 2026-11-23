# Optional host component of PortableDSP. Portable libraries keep their stock
# flags and export; this file contributes only the explicitly linked MIR targets.
include("${CMAKE_CURRENT_LIST_DIR}/mir_sdk_providers.cmake")
set(portable_sdk_mir_targets
    mir_aubio_ports mir_aubio_ooura_math mir_gist_ports mir_libxtract_ports
    mir_xtract_ooura_math mir_rubber_band_ports mir_essentia_reference_ports
    rhythm_reference_ports rhythm_reference_storage rhythm_reference_peaks rhythm_probabilistic_reference
    mir_librosa_ports mir_libfmp_ports mir_silvet_ports mir_chordino_ports mir_source_time mir_nnls_math
    desktop_fourier_backend mir_native_fourier_backend mir_native_pocketfft_service
    desktop_pffft_backend desktop_soxr_backend)
foreach(target IN LISTS portable_sdk_mir_targets)
    target_include_directories(${target} INTERFACE $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)
    set_target_properties(${target} PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
endforeach()
add_custom_target(portable_sdk_mir ALL)
add_dependencies(portable_sdk_mir ${portable_sdk_mir_targets})
install(TARGETS ${portable_sdk_mir_targets} EXPORT portable_sdk_mir_reference_targets
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
install(EXPORT portable_sdk_mir_reference_targets NAMESPACE PortableDSP::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/PortableDSP)
install(DIRECTORY
    "${PROJECT_SOURCE_DIR}/libs/rhythm_reference_ports/include/"
    "${PROJECT_SOURCE_DIR}/libs/mir_reference_ports/include/"
    "${PROJECT_SOURCE_DIR}/libs/mir_classical_ports/include/"
    "${PROJECT_SOURCE_DIR}/libs/mir_librosa_ports/include/"
    "${PROJECT_SOURCE_DIR}/libs/mir_libfmp_ports/include/"
    "${PROJECT_SOURCE_DIR}/libs/mir_silvet_ports/include/"
    "${PROJECT_SOURCE_DIR}/libs/mir_chordino_ports/include/"
    "${PROJECT_SOURCE_DIR}/libs/mir_source_time/include/"
    "${PROJECT_SOURCE_DIR}/libs/mir_nnls_math/include/"
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR} PATTERN "DEPS" EXCLUDE)
install(FILES
    "${PROJECT_SOURCE_DIR}/adapters/desktop/fourier/kiss_backend.h"
    "${PROJECT_SOURCE_DIR}/adapters/desktop/fourier/ooura_backend.h"
    "${PROJECT_SOURCE_DIR}/adapters/desktop/fourier/pffft_backend.h"
    "${PROJECT_SOURCE_DIR}/adapters/desktop/mir_fourier/native_pocketfft_service.h"
    "${PROJECT_SOURCE_DIR}/adapters/desktop/mir_fourier/native_kiss_backend.h"
    "${PROJECT_SOURCE_DIR}/adapters/desktop/resampling/soxr_backend.h"
    DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
install(FILES
    "${PROJECT_SOURCE_DIR}/libs/rhythm_reference_ports/COPYING"
    "${PROJECT_SOURCE_DIR}/libs/rhythm_reference_ports/AGPL-COPYING"
    DESTINATION "${CMAKE_INSTALL_DATADIR}/PortableDSP/licenses/MIRReferences/rhythm")
set(mir_sdk_licenses "${CMAKE_INSTALL_DATADIR}/PortableDSP/licenses/MIRReferences")
install(FILES "${PROJECT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
    "${PROJECT_SOURCE_DIR}/packaging/licenses/pocketfft.txt" DESTINATION "${mir_sdk_licenses}")
install(FILES "${PROJECT_SOURCE_DIR}/libs/mir_classical_ports/COPYING"
    DESTINATION "${mir_sdk_licenses}/classical")
install(FILES "${PROJECT_SOURCE_DIR}/libs/mir_classical_ports/bindings/COPYING"
    DESTINATION "${mir_sdk_licenses}/classical/bindings")
install(FILES "${PROJECT_SOURCE_DIR}/adapters/desktop/fourier/vendor/kiss_fft130/COPYING"
    DESTINATION "${mir_sdk_licenses}/kiss-fft")
install(DIRECTORY "${PROJECT_SOURCE_DIR}/libs/mir_classical_ports/LICENSES/"
    DESTINATION "${mir_sdk_licenses}/classical")
install(FILES
    "${PROJECT_SOURCE_DIR}/libs/mir_reference_ports/src/essentia/COPYING.txt"
    DESTINATION "${mir_sdk_licenses}/essentia")
install(FILES
    "${PROJECT_SOURCE_DIR}/libs/mir_librosa_ports/COPYING"
    "${PROJECT_SOURCE_DIR}/libs/mir_librosa_ports/COPYING.numpy"
    "${PROJECT_SOURCE_DIR}/libs/mir_librosa_ports/COPYING.lapack"
    "${PROJECT_SOURCE_DIR}/libs/mir_librosa_ports/COPYING.scipy"
    "${PROJECT_SOURCE_DIR}/libs/mir_librosa_ports/COPYING.scipy_ndimage"
    "${PROJECT_SOURCE_DIR}/libs/mir_librosa_ports/vendor/boost_math/LICENSE"
    DESTINATION "${mir_sdk_licenses}/librosa")
install(FILES "${PROJECT_SOURCE_DIR}/libs/mir_libfmp_ports/COPYING" DESTINATION "${mir_sdk_licenses}/libfmp")
foreach(family IN ITEMS mir_silvet_ports mir_chordino_ports mir_nnls_math)
    install(FILES "${PROJECT_SOURCE_DIR}/libs/${family}/COPYING" "${PROJECT_SOURCE_DIR}/libs/${family}/NOTICE"
        DESTINATION "${mir_sdk_licenses}/${family}")
endforeach()
install(FILES
    "${PROJECT_SOURCE_DIR}/adapters/desktop/fourier/pffft/COPYING.pffft"
    "${PROJECT_SOURCE_DIR}/adapters/desktop/fourier/pffft/COPYING.LGPL"
    DESTINATION "${mir_sdk_licenses}/pffft")
install(FILES
    "${PROJECT_SOURCE_DIR}/adapters/desktop/resampling/soxr/COPYING.LGPL"
    "${PROJECT_SOURCE_DIR}/adapters/desktop/resampling/soxr/NOTICE"
    DESTINATION "${mir_sdk_licenses}/soxr")
install(FILES "${PROJECT_SOURCE_DIR}/libs/mir_reference_ports/vendor/aubio_ooura/COPYING"
    DESTINATION "${mir_sdk_licenses}/aubio-ooura")
