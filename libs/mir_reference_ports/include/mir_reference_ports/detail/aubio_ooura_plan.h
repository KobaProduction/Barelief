// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstddef>
#include <memory>
#include <span>

namespace mir_fourier::detail {
// One prepared Float32 fft8g state. Forward exposes the nonnegative bins;
// inverse loads the chosen layout and applies aubio's 2/N to RDFT output.
class AubioOouraPlan {
public:
    explicit AubioOouraPlan(std::size_t samples);
    static bool required_bytes(std::size_t samples,std::size_t& bytes) noexcept;
    std::size_t size() const noexcept {return samples_;}
    std::size_t owned_bytes() const noexcept;
    bool forward(std::span<const float>) noexcept;
    bool inverse_interleaved(std::span<const float>) noexcept;
    bool inverse_split(std::span<const float>) noexcept;
    float real(std::size_t bin) const noexcept;
    float imaginary(std::size_t bin) const noexcept;
    void write_interleaved(std::span<float>) const noexcept;
    void write_split(std::span<float>) const noexcept;
    void write_time(std::span<float>) const noexcept;
    bool finite() const noexcept;
private:
    template<class Real,class Imag>
    void load_spectrum(Real real,Imag imaginary) noexcept;
    void inverse() noexcept;
    void rdft(int direction) noexcept;
    std::size_t samples_;
    std::unique_ptr<float[]> data_,tables_;
    std::unique_ptr<int[]> indices_;
};
}
