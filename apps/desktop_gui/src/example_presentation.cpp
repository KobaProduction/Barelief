#include <core_app/editor_example_graph.h>
#include <application/editor_contracts.h>
#include <core_app/example_presentation.h>
#include <core_app/plot_composition.h>
#include <core_app/scheme_editor/numeric_editor_model.h>
#include <core_app/scheme_editor/audio_node_model.h>
#include <barelief/ui_text.h>
#include <barelief/classic_spectrogram_colors.h>
#include <QJsonArray>
#include <QJsonDocument>
#include <algorithm>
namespace {
QString view_key(const QString& device,const QString& graph,application::editor_graph::NodeId id) {
    return QString::fromLatin1(QJsonDocument(QJsonArray{device,graph,id}).toJson(QJsonDocument::Compact).toHex());
}
QJsonArray sections_for(const NumericExampleGraph& example,application::editor_graph::NodeId view) {
    QJsonArray result;
    for(const auto& section:example.sections)if(section.view==view)
        result.append(QJsonObject{{"label",QString::fromUtf8(section.label)},
            {"begin",qint64(section.begin)},{"count",qint64(section.count)}});
    return result;
}
void configure_compact_layout(QJsonObject& view,const NumericExampleGraph& example,application::editor_graph::NodeId id) {
    for(const auto& layout:example.compact_layouts)if(layout.view==id) {
        QJsonArray boundaries;for(double value:layout.broadband_centers_hz)boundaries.append(value);
        auto sections=sections_for(example,id);if(!sections.isEmpty())sections.removeLast();
        view["compact_layout"]=QJsonObject{{"broadband_centers_hz",boundaries},{"first_midi",int(layout.first_midi)},{"broadband_sections",sections}};
        view["minimum"]=0;view["maximum"]=255;view["auto_range"]=false;view["value_scale"]="linear";
    }
}
void configure_research_surface(QJsonObject& view,const NumericExampleGraph& example) {
    if(example.compact_layouts.empty() || view["kind"]!="AudioSurfaceView")return;
    QJsonArray stops;
    const auto colors=classicSpectrogramStops();
    for(const auto& [position,color]:colors)stops.append(QJsonObject{{"position",position},{"color",color.name()}});
    const QJsonObject options{{"gradient_stops",stops},{"y_range_mode","manual"},{"y_min",0},{"y_max",255}};
    view["surface_override"]=QJsonObject{{"enabled",true},{"values",options}};
    view["minimum"]=0;view["maximum"]=255;view["auto_range"]=false;view["value_scale"]="linear";
}
void apply_scalar_labels(NumericEditorGraphModel* model,const NumericExampleScalarNames& names) {
    auto* node=model->delegateModel<AudioNodeModel>(names.view);
    if(!node)return;
    QJsonObject inputs;
    for(std::size_t port=0;port<names.labels.size();++port)
        inputs[QString::number(port)]=QJsonObject{{"enabled",true},{"display_name_key",names.labels[port]}};
    auto presentation=node->presentation();
    presentation["scalar_inputs"]=inputs;
    node->set_presentation(presentation);
}
void apply_stream_labels(NumericEditorGraphModel* model,const NumericExampleStreamNames& stream) {
    auto* node=model->delegateModel<AudioNodeModel>(stream.selector);
    if(!node)return;
    QJsonArray labels;
    for(const auto* label:stream.labels)labels.append(ui::text(label));
    auto presentation=node->presentation();
    presentation["stream_names"]=labels;
    node->set_presentation(presentation);
}
QJsonArray port_order_json(const std::vector<application::editor_graph::PortId>& ports) {
    QJsonArray result;
    for(const auto port:ports)result.append(int(port));
    return result;
}
void apply_port_order(NumericEditorGraphModel* model,const NumericExamplePortOrder& order) {
    auto* node=model->delegateModel<AudioNodeModel>(order.node);if(!node)return;
    auto presentation=node->presentation();
    presentation["input_port_order"]=port_order_json(order.inputs);
    presentation["output_port_order"]=port_order_json(order.outputs);
    node->set_presentation(presentation);
}

void apply_node_label(NumericEditorGraphModel* model,const NumericExampleNodeName& name) {
    auto* node=model->delegateModel<AudioNodeModel>(name.node);
    if(!node)return;
    auto presentation=node->presentation();
    const auto title=QString::fromUtf8(name.label).trimmed();
    presentation.remove("display_name");
    if(title.isEmpty())presentation.remove("display_name_key");
    else presentation["display_name_key"]=title;
    node->set_presentation(presentation);
}
void configure_research_modes(QJsonObject& view,std::string_view kind) {
    if(kind=="CompactSpectrogramView")view["plot_modes"]=QJsonArray{"compact2d"};
    if(kind=="ClassicSpectrogramView")view["plot_modes"]=QJsonArray{"classic2d"};
}
QJsonObject matrix_view_preferences(const NumericExampleGraph& example,const QString& device,const QString& graph,
    const application::editor_graph::ConfiguredProcessingNode& node) {
    const auto id=node.id;
        QJsonObject view{{"node",id},{"device",device},{"graph",graph},
            {"kind",QString::fromStdString(node.kind)},{"instance",0},{"open",true},
            {"plot_sections",sections_for(example,id)}};
        const auto descriptor=presentation::plot_descriptor_preferences(
            presentation::PlotDescriptor{{"image2d","surface3d"},{"Graphs","Audio","Signals"},true});
        for(auto field=descriptor.begin();field!=descriptor.end();++field)view[field.key()]=field.value();
        configure_compact_layout(view,example,id);configure_research_surface(view,example);
        configure_research_modes(view,node.kind);return view;
}
void open_initial_view(QJsonObject& preferences,const NumericExampleGraph& example,const QString& device,const QString& graph,
    const application::editor_graph::NumericProcessingGraph& editor) {
    if(!example.initial_graph_node)return;
    const auto id=*example.initial_graph_node;
    const auto key=view_key(device,graph,id);
    if(preferences.contains(key))return;
    const auto node=std::find_if(editor.nodes.begin(),editor.nodes.end(),[&](const auto& value){return value.id==id;});
    if(node!=editor.nodes.end())
        preferences[key]=QJsonObject{{"node",id},{"device",device},{"graph",graph},
            {"kind",QString::fromStdString(node->kind)},{"instance",0},{"open",true}};
}
}

QJsonObject example_view_preferences(const NumericExampleGraph& example,const QString& device,const QString& graph) {
    QJsonObject preferences;
    const auto editor=editor_example_graph(example);
    for(const auto id:example.audio_matrix_views) {
        const auto node=std::find_if(editor.nodes.begin(),editor.nodes.end(),[=](const auto& value){return value.id==id;});
        if(node==editor.nodes.end())continue;
        const auto key=view_key(device,graph,id);
        preferences[key]=matrix_view_preferences(example,device,graph,*node);
    }
    open_initial_view(preferences,example,device,graph,editor);
    return preferences;
}
QJsonObject example_presentation(const NumericExampleGraph& example,const QString& device,const QString& graph) {
    return {{"version",1},{"graph_views",example_view_preferences(example,device,graph)},
        {"graph_rendering",QJsonObject{}},{"workspace",QJsonObject{}},
        {"show_raw_samples",true},{"show_amplitudes",true},{"show_test_amplitudes",true},
        {"show_spectrogram",true},{"show_data_flow",true}};
}
static void apply_piano_first_note(NumericEditorGraphModel* model,int id,unsigned first) {
    auto* node=model->delegateModel<AudioNodeModel>(id);
    if(!node)return;
    auto options=node->presentation();options["first_midi"]=int(first);
    node->set_presentation(options);
}
static void apply_example_node_labels(NumericEditorGraphModel* model,const NumericExampleGraph& example) {
    for(const auto& names:example.scalar_names)apply_scalar_labels(model,names);
    for(const auto& stream:example.streams)apply_stream_labels(model,stream);
    for(const auto& name:example.node_names)apply_node_label(model,name);
}
void apply_example_labels(NumericEditorGraphModel* model,const NumericExampleGraph& example) {
    if(!model)return;
    apply_example_node_labels(model,example);
    for(const auto& order:example.port_orders)apply_port_order(model,order);
    for(const auto& [id,first]:example.piano_first_notes)apply_piano_first_note(model,id,first);
}
