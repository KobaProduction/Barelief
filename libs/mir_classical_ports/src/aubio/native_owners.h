// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "native_internal.h"
#include <memory>
namespace mir_classical_ports::aubio::detail {
template<class T,void(*Dispose)(T*)> class SourceOwner {
public:
    SourceOwner()=default;
    ~SourceOwner(){Dispose(pointer_);}
    SourceOwner(const SourceOwner& other):pointer_(other.pointer_?clone_native(other.pointer_):nullptr){}
    SourceOwner& operator=(const SourceOwner& other) {if(this!=&other){SourceOwner copy(other);std::swap(pointer_,copy.pointer_);}return *this;}
    bool compatible(const SourceOwner& other) const noexcept {return compatible_native(pointer_,other.pointer_);}
    bool copy_from(const SourceOwner& other) noexcept {return copy_native(pointer_,other.pointer_);}
    SourceOwner& operator=(T* value) noexcept {if(pointer_!=value){Dispose(pointer_);pointer_=value;}return *this;}
    operator T*() const noexcept {return pointer_;}
    T* operator->() const noexcept {return pointer_;}
    explicit operator bool() const noexcept {return pointer_!=nullptr;}
private:T* pointer_=nullptr;
};
using OwnedVector=SourceOwner<fvec_t,del_fvec>;
using OwnedSpectrum=SourceOwner<cvec_t,del_cvec>;
using OwnedFourier=SourceOwner<aubio_fft_t,del_aubio_fft>;
template<class T> struct SourceArrayAllocation {T* pointer;std::size_t count;};
template<class T> SourceArrayAllocation<T> make_source_array(std::size_t n){return {new T[n]{},n};}
template<class T> class SourceArray {
public:
    SourceArray()=default;
    ~SourceArray(){delete[] pointer_;}
    SourceArray(const SourceArray& other):pointer_(other.count_?new T[other.count_]{}:nullptr),count_(other.count_){std::copy_n(other.pointer_,count_,pointer_);}
    SourceArray& operator=(const SourceArray& other){if(this!=&other){SourceArray copy(other);std::swap(pointer_,copy.pointer_);std::swap(count_,copy.count_);}return *this;}
    bool compatible(const SourceArray& other) const noexcept {return count_==other.count_;}
    bool copy_from(const SourceArray& other) noexcept {if(!compatible(other))return false;std::copy_n(other.pointer_,count_,pointer_);return true;}
    SourceArray& operator=(SourceArrayAllocation<T> array) noexcept {delete[] pointer_;pointer_=array.pointer;count_=array.count;return *this;}
    SourceArray& operator=(T* value) noexcept {if(pointer_!=value){delete[] pointer_;pointer_=value;count_=0;}return *this;}
    operator T*() const noexcept {return pointer_;}
    explicit operator bool() const noexcept {return pointer_!=nullptr;}
    T& operator[](std::size_t i) const noexcept {return pointer_[i];}
    std::size_t bytes() const noexcept {return count_*sizeof(T);}
private:T* pointer_=nullptr;std::size_t count_=0;
};
}
#undef AUBIO_ARRAY
#define AUBIO_ARRAY(T,n) make_source_array<T>(n)
