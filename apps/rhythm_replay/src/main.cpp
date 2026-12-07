#include <rhythm_replay/replay.h>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QRegularExpression>
#include <QTextStream>

namespace {
rhythm_replay::BeatGraph beat_graph(QCommandLineParser& parser) {
    using rhythm_replay::BeatGraph;
    const auto graph=parser.value("graph");
    if(graph=="reference-beat")return BeatGraph::Reference;
    if(graph=="compact-reference-beat")return BeatGraph::Compact;
    if(graph=="matched-mel-beat")return BeatGraph::MatchedMel;
    if(graph=="replay")return BeatGraph::Replay;
    if(graph=="streaming-rhythm")return BeatGraph::StreamingRhythm;
    parser.showHelp(2);
}
void register_options(QCommandLineParser& parser) {
    parser.setApplicationDescription("Replay audio through Barelief's normalized graph without playback or labels");
    parser.addHelpOption();
    parser.addOptions({{{"i","input"},"Audio file","file"},{{"o","out"},"New or empty output directory","directory"},
        {"packet-samples","PCM packet size (maximum 4096)","samples","256"},{"analysis-rate","Analysis rate: 30, 45, 60","Hz","60"},
        {"graph","Replay graph: replay, reference-beat, compact-reference-beat, matched-mel-beat, streaming-rhythm","id","replay"},
        {"drop-sample","Skip one 512-sample beat comparison packet at this source sample offset","sample","0"},
        {"dsp-workers","Compute workers excluding coordinator (1..16)","count","4"},
        {"runtime-stats","Export cold StreamingRhythm node/scheduler elapsed diagnostics after EOF drain"},
        {"streaming-capacity","Measure corrected-paced producer plus minimal all20 synchronous sink"},
        {"streaming-policy-id","Declared selected streaming policy identity","id"},
        {"streaming-tempo-refinement","Tempo refinement: preliminary-only, refine-when-ready or refine-when-needed","mode","refine-when-needed"},
        {"streaming-budget-ops","Streaming analyzer computation budget","operations","30000"},
        {"streaming-refinement-period-frames","Refine-when-needed permission period","frames","1"},
        {"streaming-adaptive-refinement","Corrected-paced adaptive refinement in refine-when-needed mode [maximum period, stable frames]","json"},
        {"streaming-postdurational-accents","Export causal postdurational accent predictions from ordinary corrected streaming rhythm PCM"},
        {"streaming-note-onsets","Select the onset lane on the shared Streaming graph: off, legacy, or local-peak","mode"},
        {"streaming-peak96-spectral-roles","Evaluate the low/upper spectral-role hypothesis on ordinary corrected streaming rhythm PCM"},
        {"streaming-pcm-energy-phase-at-raw","Assess one conditional phase at the first complete Streaming receiver whose trigger covers this RAW sample count","samples"},
        {"streaming-pcm-energy-owner","Allow the nominated PCM energy phase to qualify in Streaming owner publication"},
        {"streaming-beat-phase-update","Beat phase update: auto, per-block or hold-and-recalculate","policy"},
        {"streaming-timing","Streaming timing profile: diagnostic-unpaced or corrected-paced","id","diagnostic-unpaced"},
        {"streaming-source-prefix-samples","Diagnostic-unpaced Streaming prefix in decoded source frames","samples"},
        {"streaming-owner-timing","Corrected-paced caller timing [primitive leases, required lead, owner visibility lag], in seconds","json"},
        {"streaming-controlled-c1","Use the declared Bass/Hat source model for controlled streaming rhythm PCM evidence"},
        {"reference-trace","Export Float32 PCM/FFT/power/Mel/dB for numerical reference comparisons"}});
}
unsigned parse_workers(QCommandLineParser& parser) {
    bool workers_valid=false;
    const auto workers=parser.value("dsp-workers").toUInt(&workers_valid);
    if(!workers_valid || workers<1 || workers>16)parser.showHelp(2);
    return workers;
}
rhythm_replay::StreamingTimingMode streaming_timing(QCommandLineParser& parser) {
    const auto value=parser.value("streaming-timing");
    if(value=="diagnostic-unpaced")return rhythm_replay::StreamingTimingMode::DiagnosticUnpaced;
    if(value=="corrected-paced")return rhythm_replay::StreamingTimingMode::CorrectedPaced;
    parser.showHelp(2);
}
std::uint64_t streaming_integer(QCommandLineParser& parser,const QString& key,bool positive=false) {
    bool valid=false;const auto value=parser.value(key).toULongLong(&valid);
    if(!valid || value>UINT32_MAX || (positive && !value))parser.showHelp(2);
    return value;
}
std::optional<rhythm_replay::StreamingAdaptiveRefinement> streaming_adaptive_refinement(QCommandLineParser& parser) {
    const auto values=parser.values("streaming-adaptive-refinement");
    if(values.empty())return {};
    if(values.size()!=1)parser.showHelp(2);
    static const QRegularExpression pair(R"(\A\s*\[\s*([1-9][0-9]*)\s*,\s*([1-9][0-9]*)\s*\]\s*\z)");
    const auto match=pair.match(values.front());
    bool maximum_valid=false,stable_valid=false;
    const auto maximum=match.captured(1).toUInt(&maximum_valid),stable=match.captured(2).toUInt(&stable_valid);
    if(!maximum_valid || !stable_valid)parser.showHelp(2);
    return rhythm_replay::StreamingAdaptiveRefinement{maximum,stable};
}
void parse_streaming_graph_policy(QCommandLineParser& parser,rhythm_replay::Options& result) {
    const bool streaming_policy_requested=parser.isSet("streaming-policy-id") || parser.isSet("streaming-tempo-refinement") ||
        parser.isSet("streaming-budget-ops") || parser.isSet("streaming-refinement-period-frames");
    if(result.beat_graph!=rhythm_replay::BeatGraph::StreamingRhythm && streaming_policy_requested)parser.showHelp(2);
    result.streaming_tempo_refinement=parser.value("streaming-tempo-refinement");result.streaming_policy_id=parser.value("streaming-policy-id");
    result.streaming_budget_ops=streaming_integer(parser,"streaming-budget-ops");
    result.streaming_refinement_period_frames=std::uint32_t(streaming_integer(parser,"streaming-refinement-period-frames",true));
    result.streaming_controlled_c1=parser.isSet("streaming-controlled-c1");
    result.streaming_postdurational_accents=parser.isSet("streaming-postdurational-accents");
    const auto onsets=parser.values("streaming-note-onsets");
    if(onsets.size()>1 || (parser.isSet("streaming-note-onsets") && onsets.value(0).isEmpty()))parser.showHelp(2);
    result.streaming_note_onsets=onsets.value(0);
    result.streaming_peak96_spectral_roles=parser.isSet("streaming-peak96-spectral-roles");
}
void parse_streaming_energy(QCommandLineParser& parser,rhythm_replay::Options& result) {
    const auto requests=parser.values("streaming-pcm-energy-phase-at-raw");
    if(requests.size()>1)parser.showHelp(2);
    if(!requests.empty())result.streaming_pcm_energy_phase_at_raw=streaming_integer(parser,"streaming-pcm-energy-phase-at-raw",true);
    result.streaming_pcm_energy_owner=parser.isSet("streaming-pcm-energy-owner");
    const auto energy=parser.values("streaming-beat-phase-update");
    if(energy.size()>1 || (energy.size()==1 && energy.front().isEmpty()))throw std::invalid_argument("Specify at most one beat phase update");
    if(!energy.empty())result.streaming_beat_phase_update=energy.front();
}
rhythm_replay::Options streaming_options(QCommandLineParser& parser,rhythm_replay::Options result) {
    parse_streaming_graph_policy(parser,result);
    parse_streaming_energy(parser,result);
    const auto authority=parser.values("streaming-owner-timing");
    if(authority.size()>1)parser.showHelp(2);
    if(!authority.empty())result.streaming_owner_timing=authority.front();
    result.streaming_adaptive_refinement=streaming_adaptive_refinement(parser);
    const auto prefixes=parser.values("streaming-source-prefix-samples");
    if(prefixes.size()>1)parser.showHelp(2);
    if(!prefixes.empty())result.streaming_source_prefix_samples=streaming_integer(parser,"streaming-source-prefix-samples",true);
    return result;
}
rhythm_replay::Options validated_options(QCommandLineParser& parser,qulonglong packet,unsigned rate) {
    const auto graph=beat_graph(parser);
    bool drop_valid=false;const auto drop=parser.value("drop-sample").toULongLong(&drop_valid);
    const auto workers=parse_workers(parser);
    const auto timing=streaming_timing(parser);
    if(graph!=rhythm_replay::BeatGraph::StreamingRhythm && timing!=rhythm_replay::StreamingTimingMode::DiagnosticUnpaced)parser.showHelp(2);
    if(!drop_valid)parser.showHelp(2);
    const bool comparison=graph!=rhythm_replay::BeatGraph::Replay && graph!=rhythm_replay::BeatGraph::StreamingRhythm;
    const auto size=comparison && !parser.isSet("packet-samples")?512:std::size_t(packet);
    return streaming_options(parser,{parser.value("input"),parser.value("out"),size,rate,parser.isSet("reference-trace"),graph,drop,workers,parser.isSet("runtime-stats"),timing,parser.isSet("streaming-capacity")});
}
rhythm_replay::Options options(QCoreApplication& app) {
    QCommandLineParser parser;
    register_options(parser);
    parser.process(app);
    bool packet_valid=false,rate_valid=false;
    const auto packet=parser.value("packet-samples").toULongLong(&packet_valid);
    const auto rate=parser.value("analysis-rate").toUInt(&rate_valid);
    if(!packet_valid || !rate_valid || !parser.isSet("input") || !parser.isSet("out"))parser.showHelp(2);
    return validated_options(parser,packet,rate);
}
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    const auto result=rhythm_replay::run(options(app));
    if(!result.success){QTextStream(stderr)<<result.error<<'\n';return 1;}
    QTextStream(stdout)<<"Replay complete: "<<result.input_samples<<" samples, "<<result.analysis_frames<<" analysis frames\n";
    return 0;
}
