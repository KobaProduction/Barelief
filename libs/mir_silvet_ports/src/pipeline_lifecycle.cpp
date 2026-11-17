// SPDX-License-Identifier: GPL-2.0-or-later
// Native source decomposition of Cannam/Benetos Silvet, pin830d348f.
#include "mir_silvet_ports/pipeline.h"
#include "Instruments.h"
#include "MedianFilter.h"
#include "EM.h"
#include "LiveInstruments.h"
#include "FlattenDynamics.h"
#include "cq/cq/CQSpectrogram.h"
#include "cq/src/dsp/Resampler.h"
#include <algorithm>
#include <cassert>
#include <cmath>
#include <climits>
#include <cstdio>
#include <iostream>
namespace mir_silvet_ports {
using namespace std;
using namespace cq;
using RealTime=mir_source_time::SourceRealTime;
static constexpr int processingSampleRate=44100,binsPerSemitoneLive=1,binsPerSemitoneNormal=5;
static constexpr int minInputSampleRate=100,maxInputSampleRate=192000;
static bool supported_input_rate(float rate) noexcept {
    return std::isfinite(rate) && rate>=minInputSampleRate && rate<=maxInputSampleRate;
}
Pipeline::Pipeline(float inputSampleRate,std::shared_ptr<const mir_fourier::NativeFourierService> fourier) :
    m_inputSampleRate(inputSampleRate),
    m_fourier(std::move(fourier)),
    m_instruments(InstrumentPack::listInstrumentPacks()),
    m_liveInstruments(LiveAdapter::adaptAll(m_instruments)),
    m_resampler(0),
    m_flattener(0),
    m_cq(0),
    m_mode(HighQualityMode),
    m_fineTuning(false),
    m_instrument(0),
    m_colsPerSec(50),
    m_haveStartTime(false)
{
}

Pipeline::~Pipeline()
{
    delete m_resampler;
    delete m_flattener;
    delete m_cq;
    for (int i = 0; i < (int)m_postFilter.size(); ++i) {
        delete m_postFilter[i];
    }
}

float
Pipeline::getParameter(string identifier) const
{
    if (identifier == "mode") {
        return (float)(int)m_mode;
    } else if (identifier == "finetune") {
        return m_fineTuning ? 1.f : 0.f;
    } else if (identifier == "instrument") {
        return m_instrument;
    }
    return 0;
}

void
Pipeline::setParameter(string identifier, float value) 
{
    if (identifier == "mode") {
        m_mode = (ProcessingMode)(int)(value + 0.5);
    } else if (identifier == "finetune") {
        m_fineTuning = (value > 0.5);
    } else if (identifier == "instrument") {
        m_instrument = lrintf(value);
    }
}

bool
Pipeline::initialise(size_t channels, size_t stepSize, size_t blockSize)
{
    if (!supported_input_rate(m_inputSampleRate)) {
	cerr << "Pipeline::initialise: Unsupported input sample rate "
             << m_inputSampleRate << " (supported min " << minInputSampleRate
             << ", max " << maxInputSampleRate << ")" << endl;
        return false;
    }

    if (channels < 1 ||
	channels > 1) {
	cerr << "Pipeline::initialise: Unsupported channel count " << channels
             << " (supported min " << 1 << ", max "
             << 1 << ")" << endl;
        return false;
    }

    if (stepSize != blockSize) {
	cerr << "Pipeline::initialise: Step size must be the same as block size ("
	     << stepSize << " != " << blockSize << ")" << endl;
	return false;
    }

    m_blockSize = blockSize;

    reset();

    return true;
}

cq::CQParameters make_source_cqt_parameters(Pipeline::ProcessingMode mode,std::shared_ptr<const mir_fourier::NativeFourierService> fourier) {
    double maxFreq=14700;
    if (mode==Pipeline::LiveMode) maxFreq*=powf(2.0,-1.0/30.0);
    double minFreq=27.5;
    if (mode==Pipeline::LiveMode) minFreq*=2;
    int bpo=12*(mode==Pipeline::LiveMode?binsPerSemitoneLive:binsPerSemitoneNormal);
    CQParameters params(processingSampleRate,minFreq,maxFreq,bpo);
    params.fourier=fourier;params.q=0.8;params.atomHopFactor=mode==Pipeline::LiveMode?1.0:0.3;
    params.threshold=0.0005;params.decimator=mode==Pipeline::LiveMode?CQParameters::FasterDecimator:CQParameters::BetterDecimator;
    params.window=CQParameters::Hann;return params;
}

cq::CQParameters Pipeline::cqt_parameters() const {return make_source_cqt_parameters(m_mode,m_fourier);}
const InstrumentPack& Pipeline::getPack(int instrument) const {
    return m_mode==LiveMode?m_liveInstruments[instrument]:m_instruments[instrument];
}
void Pipeline::reset_post_filters() {
    for (auto* filter:m_postFilter) delete filter;
    m_postFilter.clear();
    for (int i=0;i<getPack(0).templateNoteCount;++i) m_postFilter.push_back(new MedianFilter<double>(3));
}
void Pipeline::reset_history() {
    m_pianoRoll.clear();m_inputGains.clear();m_columnCount=0;m_resampledCount=0;
    m_startTime=RealTime{};m_haveStartTime=false;
    // Source reset deliberately retains m_current and m_pianoRollShifts.
}

static int reset_sample_rate(float value) {
    const double rate=std::trunc(double(value));
    if(!std::isfinite(rate) || rate<1 || rate>INT_MAX)
        throw std::invalid_argument("Silvet input sample rate outside source integer domain");
    return int(rate);
}

void Pipeline::reset() {
    const auto sample_rate=reset_sample_rate(m_inputSampleRate);
    auto flattener=std::make_unique<FlattenDynamics>(sample_rate);
    auto resampler=m_inputSampleRate!=processingSampleRate
        ?std::make_unique<Resampler>(sample_rate,processingSampleRate):nullptr;
    auto cqt=std::make_unique<CQSpectrogram>(cqt_parameters(),CQSpectrogram::InterpolateLinear);
    delete m_resampler;delete m_flattener;delete m_cq;
    m_resampler=resampler.release();
    m_flattener=flattener.release();
    m_cq=cqt.release();
    m_colsPerSec=50;reset_post_filters();reset_history();
}

int Pipeline::source_column_hop() const {return m_cq?m_cq->getColumnHop():62;}

std::vector<std::string> Pipeline::instrument_names() const {
    std::vector<std::string> result;
    for (const auto& pack:m_instruments) result.push_back(pack.name);
    return result;
}

}
