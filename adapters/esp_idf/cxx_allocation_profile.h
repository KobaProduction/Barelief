#pragma once

#if !defined(__cplusplus) || !defined(__STDCPP_DEFAULT_NEW_ALIGNMENT__) || __STDCPP_DEFAULT_NEW_ALIGNMENT__ != 4
#error "ESP C++ allocation profile requires -faligned-new=4 in every consumer translation unit"
#endif
