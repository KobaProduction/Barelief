// SPDX-License-Identifier: MIT
// Adapted from Vamp SDK RealTime, Copyright2000-2006 Chris Cannam/QMUL.
// See COPYING and source_manifest.json for the complete notice and pinned source.
#pragma once
#include <cstdint>
#include <limits>
namespace mir_source_time {
struct SourceRealTime {
    std::int32_t sec=0,nsec=0;
    SourceRealTime()=default;
    SourceRealTime(std::int32_t seconds,std::int32_t nanoseconds):sec(seconds),nsec(nanoseconds) {
        constexpr auto low=std::numeric_limits<std::int32_t>::min(),high=std::numeric_limits<std::int32_t>::max();
        while (nsec<=-1000000000 && sec>low) {nsec+=1000000000;--sec;}
        while (nsec>=1000000000 && sec<high) {nsec-=1000000000;++sec;}
        while (nsec>0 && sec<0) {nsec-=1000000000;++sec;}
        while (nsec<0 && sec>0) {nsec+=1000000000;--sec;}
    }
    SourceRealTime operator+(const SourceRealTime& rhs) const {return {sec+rhs.sec,nsec+rhs.nsec};}
    SourceRealTime operator-(const SourceRealTime& rhs) const {return {sec-rhs.sec,nsec-rhs.nsec};}
    SourceRealTime operator-() const {return {-sec,-nsec};}
    bool operator<(const SourceRealTime& rhs) const {return sec==rhs.sec?nsec<rhs.nsec:sec<rhs.sec;}
    bool operator==(const SourceRealTime&) const=default;
    static SourceRealTime from_seconds(double seconds) {
        if (seconds!=seconds) return {};
        if (seconds<0) return -from_seconds(-seconds);
        return {std::int32_t(seconds),std::int32_t((seconds-std::int32_t(seconds))*1000000000+0.5)};
    }
    static SourceRealTime from_frames(long frame,unsigned sample_rate) {
        if (frame<0) return -from_frames(-frame,sample_rate);
        int seconds=int(frame/long(sample_rate));
        frame-=seconds*long(sample_rate);
        int nanoseconds=int((double(frame)/double(sample_rate))*1000000000+0.5);
        return {seconds,nanoseconds};
    }
    static long to_frames(SourceRealTime time,unsigned sample_rate) {
        if (time<SourceRealTime{}) return -to_frames(-time,sample_rate);
        double seconds=time.sec+double(time.nsec)/1000000000;
        return long(seconds*sample_rate+0.5);
    }
};
}
