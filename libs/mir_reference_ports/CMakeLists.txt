# Metadata only: this target never links source-derived family implementations.
add_library(mir_reference_catalogue STATIC src/source_catalogue.cpp)
target_include_directories(mir_reference_catalogue PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>)
target_compile_features(mir_reference_catalogue PUBLIC cxx_std_20)
set_property(TARGET mir_reference_catalogue PROPERTY SPDX_LICENSE_IDENTIFIER "MIT")
# Optional platform-neutral aubio math, shared by source processors and desktop FFT.
add_library(mir_aubio_ooura_math STATIC EXCLUDE_FROM_ALL src/aubio_ooura.cpp vendor/aubio_ooura/ooura_fft8g.c)
target_include_directories(mir_aubio_ooura_math PRIVATE vendor/aubio_ooura)
target_compile_features(mir_aubio_ooura_math PUBLIC cxx_std_20)
target_link_libraries(mir_aubio_ooura_math PUBLIC dsp_kernels mir_reference_catalogue)
set_target_properties(mir_aubio_ooura_math PROPERTIES
    AUTOMOC OFF C_STANDARD 99 CXX_STANDARD 20 SPDX_LICENSE_IDENTIFIER "GPL-3.0-or-later")
if(CMAKE_C_COMPILER_ID STREQUAL "GNU")
    target_compile_options(mir_aubio_ooura_math PRIVATE -fstack-usage)
endif()

add_library(mir_xtract_ooura_math STATIC EXCLUDE_FROM_ALL src/fftsg_backend.cpp vendor/libxtract_fftsg/fftsg.c)
target_compile_definitions(mir_xtract_ooura_math PRIVATE
    bitrv2=barelief_xtract_ooura_bitrv2
    bitrv208=barelief_xtract_ooura_bitrv208
    bitrv208neg=barelief_xtract_ooura_bitrv208neg
    bitrv216=barelief_xtract_ooura_bitrv216
    bitrv216neg=barelief_xtract_ooura_bitrv216neg
    bitrv2conj=barelief_xtract_ooura_bitrv2conj
    cdft=barelief_xtract_ooura_cdft
    cftb040=barelief_xtract_ooura_cftb040
    cftb1st=barelief_xtract_ooura_cftb1st
    cftbsub=barelief_xtract_ooura_cftbsub
    cftf040=barelief_xtract_ooura_cftf040
    cftf081=barelief_xtract_ooura_cftf081
    cftf082=barelief_xtract_ooura_cftf082
    cftf161=barelief_xtract_ooura_cftf161
    cftf162=barelief_xtract_ooura_cftf162
    cftf1st=barelief_xtract_ooura_cftf1st
    cftfsub=barelief_xtract_ooura_cftfsub
    cftfx41=barelief_xtract_ooura_cftfx41
    cftleaf=barelief_xtract_ooura_cftleaf
    cftmdl1=barelief_xtract_ooura_cftmdl1
    cftmdl2=barelief_xtract_ooura_cftmdl2
    cftrec4=barelief_xtract_ooura_cftrec4
    cftrec4_th=barelief_xtract_ooura_cftrec4_th
    cfttree=barelief_xtract_ooura_cfttree
    cftx020=barelief_xtract_ooura_cftx020
    dctsub=barelief_xtract_ooura_dctsub
    ddct=barelief_xtract_ooura_ddct
    ddst=barelief_xtract_ooura_ddst
    dfct=barelief_xtract_ooura_dfct
    dfst=barelief_xtract_ooura_dfst
    dstsub=barelief_xtract_ooura_dstsub
    makect=barelief_xtract_ooura_makect
    makeipt=barelief_xtract_ooura_makeipt
    makewt=barelief_xtract_ooura_makewt
    rdft=barelief_xtract_ooura_rdft
    rftbsub=barelief_xtract_ooura_rftbsub
    rftfsub=barelief_xtract_ooura_rftfsub
)
target_compile_features(mir_xtract_ooura_math PUBLIC cxx_std_20)
target_link_libraries(mir_xtract_ooura_math PUBLIC dsp_kernels mir_reference_catalogue)
set_target_properties(mir_xtract_ooura_math PROPERTIES AUTOMOC OFF C_STANDARD 99 SPDX_LICENSE_IDENTIFIER Zlib)

# Family targets are registered explicitly when their local-source closure lands.
# They are not installed in the ordinary portable SDK.

option(BARELIEF_MIR_ESSENTIA_REFERENCES "Build optional local C++ Essentia source references" OFF)
if(BARELIEF_MIR_ESSENTIA_REFERENCES)
    include(${CMAKE_CURRENT_LIST_DIR}/essentia.cmake)
endif()
