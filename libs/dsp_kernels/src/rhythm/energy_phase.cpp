#include <dsp_kernels/energy_phase.h>
#include "state.h"
#include <algorithm>
#include <cmath>
#include <complex>
#include <limits>
#include <numbers>

namespace dsp_kernels::rhythm {
namespace {
using Phasor=std::complex<double>;
constexpr auto turn=2*std::numbers::pi;
struct WeightedPhase {
    std::array<Phasor,3> sums{};
    double mass=0;
    std::size_t first=0,last=0,count=0;
    void add(std::size_t index,double weight,Phasor slow) noexcept {
        if(!count)first=index;
        last=index;++count;mass+=weight;
        const auto nominal=slow*slow;
        sums[0]+=weight*(nominal*nominal);
        sums[1]+=weight*nominal;
        sums[2]+=weight*slow;
    }
};
bool finite_energy(double value) noexcept {return std::isfinite(value) && value>=0;}
WeightedPhase accumulate(std::span<const double> values,double hop,double period) noexcept {
    WeightedPhase result;
    const auto step=std::polar(1.,std::numbers::pi*(hop/period));
    auto slow=step;
    for(std::size_t i=1;i<values.size();++i,slow*=step){
        const auto increase=values[i]-values[i-1];
        if(increase>0)result.add(i,increase,slow);
    }
    return result;
}
double wrapped_phase(Phasor nominal,double first,double period) noexcept {
    const auto phase=std::fmod(first+std::arg(nominal)*(period/turn),period);
    return phase<0?phase+period:phase;
}
bool valid_window(std::span<const double> energies,double first,double hop,double minimum) noexcept {
    return energies.size()>=4 && std::isfinite(first) && std::isfinite(hop) && hop>0 &&
        std::isfinite(minimum) && minimum>=0 && minimum<=1 && std::ranges::all_of(energies,finite_energy);
}
std::optional<EnergyPhase> measure_phase(std::span<const double> energies,double first,double hop,
    double period) noexcept {
    if(!std::isfinite(period) || period<hop)return {};
    const auto fit=accumulate(energies,hop,period);
    if(fit.count<3 || double(fit.last-fit.first)*hop<4*period || !std::isfinite(fit.mass))return {};
    const std::array values{std::abs(fit.sums[0])/fit.mass,std::abs(fit.sums[1])/fit.mass,std::abs(fit.sums[2])/fit.mass};
    const auto phase=wrapped_phase(fit.sums[1],first,period);
    if(!std::ranges::all_of(values,finite_energy) || !std::isfinite(phase))return {};
    return EnergyPhase{phase,values,fit.count,fit.last};
}
double comparison_roundoff(std::size_t bins) noexcept {
    // Rotation and weighted summation accumulate roundoff with the number
    // of bins. Treat numerical ties as ambiguous, including exact lattices.
    return 64*std::numeric_limits<double>::epsilon()*double(bins);
}
bool beats_aliases(const EnergyPhase& phase,double minimum,double roundoff) noexcept {
    const auto& values=phase.coherence;
    return values[1]>=minimum && values[1]-std::max(values[0],values[2])>roundoff;
}
EnergyPhase bounded(EnergyPhase phase) noexcept {
    for(auto& coherence:phase.coherence)coherence=std::min(coherence,1.);
    return phase;
}
bool beats_distinct_proposals(std::span<const double> periods,std::span<const double> scores,
    std::size_t winner,double roundoff) noexcept {
    // Close proposals still compete unless their periods are identical.
    for(std::size_t i=0;i<periods.size();++i){
        if(periods[winner]!=periods[i] && scores[winner]-scores[i]<=roundoff)return false;
    }
    return true;
}

std::optional<EnergyPhaseSelection> measure_proposals(std::span<const double> energies,
    std::span<const double> periods,std::span<double> scores,double first,double hop,double minimum,
    double roundoff,std::uint64_t* measured_periods) noexcept {
    std::optional<EnergyPhaseSelection> winner;
    for(std::size_t index=0;index<periods.size();++index){
        if(measured_periods)++*measured_periods;
        const auto phase=measure_phase(energies,first,hop,periods[index]);
        if(!phase)return {};
        scores[index]=phase->coherence[1];
        if(beats_aliases(*phase,minimum,roundoff) && (!winner || scores[index]>winner->phase.coherence[1]))
            winner=EnergyPhaseSelection{index,*phase};
    }
    return winner;
}
}
std::optional<EnergyPhase> energy_phase(std::span<const double> energies,double first,double hop,
    double period,double minimum) noexcept {
    if(!valid_window(energies,first,hop,minimum))return {};
    const auto phase=measure_phase(energies,first,hop,period);
    if(!phase || !beats_aliases(*phase,minimum,comparison_roundoff(energies.size())))return {};
    return bounded(*phase);
}
std::optional<EnergyPhaseSelection> select_energy_phase(std::span<const double> energies,
    std::span<const double> periods,double first,unsigned fps,double minimum) noexcept {
    return select_energy_phase(energies,periods,first,fps,minimum,nullptr);
}
std::optional<EnergyPhaseSelection> select_energy_phase(std::span<const double> energies,
    std::span<const double> periods,double first,unsigned fps,double minimum,std::uint64_t* measured_periods) noexcept {
    constexpr auto capacity=std::tuple_size_v<decltype(Output::candidates)>;
    if(!fps || periods.empty() || periods.size()>capacity)return {};
    const auto hop=1./fps;
    if(!valid_window(energies,first,hop,minimum))return {};
    const auto roundoff=comparison_roundoff(energies.size());
    std::array<double,capacity> scores{};
    auto winner=measure_proposals(energies,periods,scores,first,hop,minimum,roundoff,measured_periods);
    if(!winner || !beats_distinct_proposals(periods,scores,winner->proposal_index,roundoff))return {};
    winner->phase=bounded(winner->phase);
    return winner;
}
}
