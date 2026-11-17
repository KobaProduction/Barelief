# Exact NNLS-Chroma source from 4c5f214a75cb354f8d8c933e161377c5b4d83713.
# Test-only compatibility copy. Keep the original source cache byte-for-byte.
function(mir_prepare_nnls_original source_root output)
    set(source_path "${source_root}/nnls.c")
    file(SHA256 "${source_path}" source_sha)
    file(SHA256 "${source_root}/nnls.h" header_sha)
    if(NOT source_sha STREQUAL "15d687e019bf0f09baf3d2643905b0c01d2cc6cfb72799a4e97a95fb3ae2b9f8" OR NOT header_sha STREQUAL "3ec29d6aae6ba0adf0bf9c82ec6284b3b6846f56298097458d0d19342808cae5")
        message(FATAL_ERROR "NNLS_ORIGINAL_ROOT must contain the pinned NNLS-Chroma source and header")
    endif()

    file(READ "${source_path}" content)
    # Construction passes ncv=0. h12 forms c-1 before looking at ncv, but
    # never accesses the dummy data. Pass the second element of the same array.
    string(REPLACE ", dummy, &" ", dummy + 1, &" compatible_source "${content}")
    string(SHA256 compatible_sha "${compatible_source}")
    if(NOT compatible_sha STREQUAL "8e9457befc61b033786d7565fd820f45af85ddcaa6072c355000dd68b6c3b0ed")
        message(FATAL_ERROR "NNLS test-only source compatibility transformation changed")
    endif()
    set(compat_path "${CMAKE_CURRENT_BINARY_DIR}/mir_original_nnls_compat.c")
    file(CONFIGURE OUTPUT "${compat_path}" CONTENT "${compatible_source}" @ONLY NEWLINE_STYLE LF)
    set(${output} "${compat_path}" PARENT_SCOPE)
endfunction()
