#include <rhythm_replay/replay.h>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QTextStream>

namespace {
rhythm_replay::BeatGraph beat_graph(QCommandLineParser& parser) {
    using rhythm_replay::BeatGraph;
    const auto graph=parser.value("graph");
    if(graph=="reference-beat")return BeatGraph::Reference;
    if(graph=="compact-reference-beat")return BeatGraph::Compact;
    if(graph=="matched-mel-beat")return BeatGraph::MatchedMel;
    if(graph=="replay")return BeatGraph::Replay;
    parser.showHelp(2);
}
void register_options(QCommandLineParser& parser) {
    parser.setApplicationDescription("Replay audio through Barelief's normalized graph without playback or labels");
    parser.addHelpOption();
    parser.addOptions({{{"i","input"},"Audio file","file"},{{"o","out"},"New or empty output directory","directory"},
        {"packet-samples","PCM packet size (maximum 4096)","samples","256"},{"analysis-rate","Analysis rate: 30, 45, 60","Hz","60"},
        {"graph","Replay graph: replay, reference-beat, compact-reference-beat, matched-mel-beat","id","replay"},
        {"drop-sample","Skip one 512-sample beat comparison packet at this native sample offset","sample","0"},
        {"dsp-workers","Compute workers excluding coordinator (1..16)","count","4"},
        {"reference-trace","Export Float32 PCM/FFT/power/Mel/dB for numerical reference comparisons"}});
}
unsigned parse_workers(QCommandLineParser& parser) {
    bool workers_valid=false;
    const auto workers=parser.value("dsp-workers").toUInt(&workers_valid);
    if(!workers_valid || workers<1 || workers>16)parser.showHelp(2);
    return workers;
}
rhythm_replay::Options options(QCoreApplication& app) {
    QCommandLineParser parser;
    register_options(parser);
    parser.process(app);
    bool packet_valid=false,rate_valid=false;
    const auto packet=parser.value("packet-samples").toULongLong(&packet_valid);
    const auto rate=parser.value("analysis-rate").toUInt(&rate_valid);
    if(!packet_valid || !rate_valid || !parser.isSet("input") || !parser.isSet("out"))parser.showHelp(2);
    const auto graph=beat_graph(parser);
    bool drop_valid=false;const auto drop=parser.value("drop-sample").toULongLong(&drop_valid);
    const auto workers=parse_workers(parser);
    if(!drop_valid)parser.showHelp(2);
    const auto size=graph!=rhythm_replay::BeatGraph::Replay && !parser.isSet("packet-samples")?512:std::size_t(packet);
    return {parser.value("input"),parser.value("out"),size,rate,parser.isSet("reference-trace"),graph,drop,workers};
}
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);
    const auto result=rhythm_replay::run(options(app));
    if(!result.success){QTextStream(stderr)<<result.error<<'\n';return 1;}
    QTextStream(stdout)<<"Replay complete: "<<result.input_samples<<" samples, "<<result.analysis_frames<<" analysis frames\n";
    return 0;
}
