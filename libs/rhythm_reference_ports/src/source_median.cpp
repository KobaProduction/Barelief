// SPDX-License-Identifier: GPL-3.0-or-later
// Aubio mathutils.c fvec_median, ad5cf975aed08cc4562dd008cf9f83b12b82ffb8.
// Copyright (C) 2003-2015 Paul Brossier; decomposed C++ port (C) 2026 Koba Production.
// Comparison/swap order is intentional, including NaN; not std::nth_element.
#include "source_median.h"
#include <algorithm>
#include <limits>
#include <utility>
namespace rhythm_reference_ports::detail {
namespace {
bool terminal(std::span<float> a,std::size_t low,std::size_t high,std::size_t median,float& out) noexcept {
    if(high<=low){out=a[median];return true;}
    if(high!=low+1)return false;
    if(a[low]>a[high])std::swap(a[low],a[high]);
    out=a[median];return true;
}
void pivot(std::span<float> a,std::size_t low,std::size_t high) noexcept {
    const auto middle=(low+high)/2;
    if(a[middle]>a[high])std::swap(a[middle],a[high]);
    if(a[low]>a[high])std::swap(a[low],a[high]);
    if(a[middle]>a[low])std::swap(a[middle],a[low]);
    std::swap(a[middle],a[low+1]);
}
std::pair<std::size_t,std::size_t> partition(std::span<float> a,std::size_t low,std::size_t high) noexcept {
    auto left=low+1,right=high;
    for(;;){
        do{++left;}while(a[low]>a[left]);
        do{--right;}while(a[right]>a[low]);
        if(right<left)break;
        std::swap(a[left],a[right]);
    }
    std::swap(a[low],a[right]);return {left,right};
}
}
float aubio_source_median(std::span<float> a) noexcept {
    if(a.empty())return std::numeric_limits<float>::quiet_NaN();
    std::size_t low=0,high=a.size()-1;const auto median=(low+high)/2;float result=0;
    for(;;){
        if(terminal(a,low,high,median,result))return result;
        pivot(a,low,high);const auto [left,right]=partition(a,low,high);
        if(right<=median)low=left;
        if(right>=median)high=right-1;
    }
}
}
