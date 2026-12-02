#pragma once
#include <application/editor_contracts.h>
#include "audio_node_model.h"
#include "node_parameter_model.h"
#include "barelief/ui_text.h"
#include <QtNodes/internal/DefaultHorizontalNodeGeometry.hpp>
#include <QtNodes/internal/DefaultNodePainter.hpp>
#include <QtNodes/internal/NodeGraphicsObject.hpp>
#include <QtNodes/internal/BasicGraphicsScene.hpp>
#include <QtNodes/DataFlowGraphModel>
#include <QApplication>
#include <QFontMetricsF>
#include <QLayout>
#include <QStyleOptionButton>
#include <QStyleOptionGraphicsItem>
#include <QStyle>
#include <QPolygonF>
#include <QScopedValueRollback>
#include "embedded_widget_layout.h"
#include <cmath>
#include <core/telemetry.h>

// Presentation ordering only: every geometry API still addresses stable port indices.
class EditorNodeGeometry final : public QtNodes::DefaultHorizontalNodeGeometry {
    struct PortLabelMetrics {
        double width=0;
        int lines=1;
    };
    struct CreationMeasurement {
        QtNodes::NodeId id;
        QWidget* body=nullptr;
        QGraphicsProxyWidget* proxy=nullptr;
        QSize body_size;
        bool measured=false;

        bool matches(QWidget* widget) const {
            if(!measured || widget!=body)return false;
            return !widget || (widget->graphicsProxyWidget()==proxy && widget->size()==body_size &&
                               !(widget->sizePolicy().verticalPolicy() & QSizePolicy::ExpandFlag));
        }
        void record(QWidget* widget) {
            body=widget;
            proxy=widget?widget->graphicsProxyWidget():nullptr;
            body_size=widget?widget->size():QSize{};
            measured=true;
        }
    };
public:
    EditorNodeGeometry(QtNodes::AbstractGraphModel& model,std::function<QJsonObject()> settings)
        :DefaultHorizontalNodeGeometry(model),settings_(std::move(settings)){}
    template<class Create>
    void during_node_creation(QtNodes::NodeId id,Create create) {
        // QtNodes measures before and after embedding the widget, then asks
        // again at the end of the same constructor.
        CreationMeasurement measurement{.id=id};
        const QScopedValueRollback scope(creation_,&measurement);
        create();
    }
    double setting(const char* key,double fallback,double low,double high) const {return std::clamp(settings_().value(key).toDouble(fallback),low,high);}
    QFont label_font() const {auto f=QApplication::font();f.setPointSizeF(setting("port_font",9,7,16));return f;}
    static bool details_visible(double scale,const QFont& font) {return scale*QFontMetricsF(font).height()>=5.;}
    double pitch() const {return std::max(setting("port_spacing",52,40,160),QFontMetricsF(label_font()).height()*3+8);}
    double port_offset(QtNodes::NodeId id,QtNodes::PortType side,unsigned position) const {
        auto* n=model(id);const auto channels=n?n->grouped_channels(side):0;
        const bool stream=n && n->name()=="InputSelector" && side==QtNodes::PortType::In;
        const auto spacing=stream?QFontMetricsF(label_font()).height()+16:pitch();
        return position*spacing+(channels?position/channels*12.:0.);
    }
    double side_span(QtNodes::NodeId id,QtNodes::PortType side) const {return count(id,side)?port_offset(id,side,count(id,side)-1):0.;}
    double radius() const {return setting("port_radius",7,5,14);}
    QRectF boundingRect(QtNodes::NodeId id) const override {const double margin=radius()+10;return QRectF(QPointF{},size(id)).adjusted(-margin,-margin,margin,margin);}
    double top(QtNodes::NodeId id) const {
        int lines=1;for(const auto side:{QtNodes::PortType::In,QtNodes::PortType::Out})for(unsigned port=0;port<count(id,side);++port)lines=std::max(lines,int(label(id,side,port).count('\n')+1));
        return header_height(id,captionRect(id).height(),QFontMetricsF(label_font()),lines);
    }
    unsigned count(QtNodes::NodeId id,QtNodes::PortType side) const {return _graphModel.nodeData(id,side==QtNodes::PortType::In?QtNodes::NodeRole::InPortCount:QtNodes::NodeRole::OutPortCount).toUInt();}
    QString label(QtNodes::NodeId id,QtNodes::PortType side,unsigned port) const {return _graphModel.portData(id,side,port,QtNodes::PortRole::Caption).toString();}
    double text_width(QtNodes::NodeId id,QtNodes::PortType side) const {
        return port_label_metrics(id,side,QFontMetricsF(label_font())).width;
    }
    void recomputeSize(QtNodes::NodeId id) const override {
        BARELIEF_PROFILE_FUNCTION();
        auto* body=_graphModel.nodeData(id,QtNodes::NodeRole::Widget).value<QWidget*>();
        auto* creation=creation_ && creation_->id==id?creation_:nullptr;
        if(creation && creation->matches(body))return;
        // Qt shows an implicitly hidden widget when embedding it into a proxy.
        // A sliced rebuild chooses actual visibility after fitting the canvas.
        if(creation && !creation->measured && body && !body->graphicsProxyWidget())body->hide();
        measure_node(id,body);
        if(creation)creation->record(body);
    }
private:
    double header_height(QtNodes::NodeId id,double caption_height,const QFontMetricsF& metrics,int lines) const {
        return std::max(caption_height+labelRect(id).height()+24,2*caption_height+14+metrics.height()*lines/2);
    }
    PortLabelMetrics port_label_metrics(QtNodes::NodeId id,QtNodes::PortType side,const QFontMetricsF& metrics) const {
        PortLabelMetrics result;
        const auto ports=count(id,side);
        for(unsigned port=0;port<ports;++port){
            const auto lines=label(id,side,port).split('\n');
            result.lines=std::max(result.lines,int(lines.size()));
            for(const auto& line:lines)result.width=std::max(result.width,metrics.horizontalAdvance(line));
        }
        const auto* input=side==QtNodes::PortType::In?model(id):nullptr;
        if(input && input->name()=="InputSelector")result.width+=30;
        return result;
    }
    void size_node_body(QWidget& body) const {
        const int preferred=int(setting("node_width",200,140,400));
        body.setProperty("nodePreferredWidth",preferred);
        body.setFixedWidth(embeddedContentWidth(&body,preferred));
        if(auto* layout=body.layout()){
            const int height=embeddedContentHeight(&body);
            body.setFixedHeight(std::max(0,height));
            layout->activate();
        }
    }
    void measure_node(QtNodes::NodeId id,QWidget* body) const {
        BARELIEF_PROFILE_FUNCTION();
        if(body)size_node_body(*body);
        const auto caption=captionRect(id);
        const QFontMetricsF metrics(label_font());
        const auto inputs=port_label_metrics(id,QtNodes::PortType::In,metrics);
        const auto outputs=port_label_metrics(id,QtNodes::PortType::Out,metrics);
        const auto header=header_height(id,caption.height(),metrics,std::max(inputs.lines,outputs.lines));
        const double height=std::max(header+(body?body->height()+16.0:0.0),2*header+std::max(side_span(id,QtNodes::PortType::In),side_span(id,QtNodes::PortType::Out)));
        const auto* delegate=model(id);const bool bypass=delegate && delegate->supports_bypass();
        const double width=std::max(caption.width()+(bypass?200:80),inputs.width+outputs.width+(body?body->width():0)+64);
        _graphModel.setNodeData(id,QtNodes::NodeRole::Size,QSize(int(std::ceil(width)),int(std::ceil(height))));
    }
public:
    QPointF captionPosition(QtNodes::NodeId id) const override {
        const auto caption=captionRect(id);
        return {(size(id).width()-caption.width())/2.,8+caption.height()};
    }
    QPointF widgetPosition(QtNodes::NodeId id) const override {
        return {text_width(id,QtNodes::PortType::In)+32,top(id)+8};
    }
    QPointF portPosition(QtNodes::NodeId id,QtNodes::PortType side,QtNodes::PortIndex port) const override {
        auto* graph=dynamic_cast<QtNodes::DataFlowGraphModel*>(&_graphModel);
        auto* model=graph?graph->delegateModel<AudioNodeModel>(id):nullptr;
        const auto order=model?model->visual_port_order(side):std::vector<QtNodes::PortIndex>{};
        const auto it=std::find(order.begin(),order.end(),port);const auto position=it==order.end()?port:unsigned(it-order.begin());
        return {side==QtNodes::PortType::In?0.0:double(size(id).width()),size(id).height()/2.0+port_offset(id,side,position)-side_span(id,side)/2.};
    }
    QPointF portTextPosition(QtNodes::NodeId id,QtNodes::PortType side,QtNodes::PortIndex port) const override {
        const auto p=portPosition(id,side,port);QFontMetricsF metrics(label_font());
        return {side==QtNodes::PortType::In?16.0:double(size(id).width())-16-text_width(id,side),p.y()-metrics.height()*label(id,side,port).split('\n').size()/2.0};
    }
    std::vector<QPointF> port_positions(QtNodes::NodeId id,QtNodes::PortType side) const {
        const auto ports=count(id,side);auto* delegate=model(id);
        const auto order=delegate?delegate->visual_port_order(side):std::vector<QtNodes::PortIndex>{};
        const auto channels=delegate?delegate->grouped_channels(side):0;
        const bool stream=delegate && delegate->name()=="InputSelector" && side==QtNodes::PortType::In;
        const double spacing=stream?QFontMetricsF(label_font()).height()+16:pitch();
        const auto offset=[spacing,channels](unsigned position){return position*spacing+(channels?position/channels*12.:0.);};
        const auto box=size(id);const double span=ports?offset(ports-1):0;
        std::vector<QPointF> positions(ports);
        for(unsigned visual=0;visual<ports;++visual){
            const auto port=order.empty()?visual:order[visual];
            positions[port]={side==QtNodes::PortType::In?0.:double(box.width()),box.height()/2.+offset(visual)-span/2.};
        }
        return positions;
    }
    AudioNodeModel* model(QtNodes::NodeId id) const {
        auto* graph=dynamic_cast<QtNodes::DataFlowGraphModel*>(&_graphModel);return graph?graph->delegateModel<AudioNodeModel>(id):nullptr;
    }
    QRectF bypassRect(QtNodes::NodeId id) const {
        const auto* delegate=model(id);if(!delegate || !delegate->supports_bypass())return {};
        return {double(size(id).width())-88,4,80,std::max(22.,captionRect(id).height())};
    }
    QRectF selectorButtonRect(QtNodes::NodeId id,QtNodes::PortIndex port,const QPointF* supplied=nullptr) const {
        auto* node=model(id);if(!node || node->name()!="InputSelector" || port>=count(id,QtNodes::PortType::In) || node->configuration_role(QtNodes::PortType::In,port))return {};
        const auto channels=node->grouped_channels(QtNodes::PortType::In);
        if(channels && node->port_id(QtNodes::PortType::In,port)%channels!=0)return {};
        const QFontMetricsF metrics(label_font());const auto pin=supplied?*supplied:portPosition(id,QtNodes::PortType::In,port);
        return {20,pin.y()-(metrics.height()+10)/2,metrics.horizontalAdvance(label(id,QtNodes::PortType::In,port))+18,metrics.height()+10};
    }
    QtNodes::PortIndex selectorButtonHit(QtNodes::NodeId id,QPointF point) const {
        for(unsigned port=0;port<count(id,QtNodes::PortType::In);++port)if(selectorButtonRect(id,port).contains(point))return port;
        return QtNodes::InvalidPortIndex;
    }
    QtNodes::PortIndex checkPortHit(QtNodes::NodeId id,QtNodes::PortType side,QPointF point) const override {
        for(unsigned port=0;port<count(id,side);++port)if(QLineF(point,portPosition(id,side,port)).length()<=std::max(16.0,radius()+8))return port;
        return QtNodes::InvalidPortIndex;
    }
    int getPortSpacing() override{return int(pitch());}
private:
    std::function<QJsonObject()> settings_;
    CreationMeasurement* creation_=nullptr;
};
class EditorNodePainter final : public QtNodes::DefaultNodePainter {
public:
    void paint(QPainter* painter,QtNodes::NodeGraphicsObject& node) const override {
        BARELIEF_PROFILE_FUNCTION();
        drawNodeRect(painter,node);
        const auto& geometry=static_cast<EditorNodeGeometry&>(node.nodeScene()->nodeGeometry());
        const auto font=geometry.label_font();
        const auto scale=QStyleOptionGraphicsItem::levelOfDetailFromTransform(painter->worldTransform());
        // Keep the styled node and its validation border in overview.
        if(!EditorNodeGeometry::details_visible(scale,font))return;
        paint_details(*painter,node,geometry,font);
    }
private:
    void paint_details(QPainter& painter,QtNodes::NodeGraphicsObject& node,
                       const EditorNodeGeometry& geometry,const QFont& font) const {
        drawNodeCaption(&painter,node);drawNodeLabel(&painter,node);
        painter.save();painter.setFont(font);
        for(auto side:{QtNodes::PortType::In,QtNodes::PortType::Out})
            paint_ports(painter,node,geometry,side);
        paint_node_controls(painter,node,geometry);
        painter.restore();drawProcessingIndicator(&painter,node);drawValidationIcon(&painter,node);
    }
    static void paint_ports(QPainter& painter,QtNodes::NodeGraphicsObject& node,const EditorNodeGeometry& geometry,QtNodes::PortType side) {
        const auto positions=geometry.port_positions(node.nodeId(),side);
        for(unsigned port=0;port<positions.size();++port)paint_port(painter,node,geometry,side,port,positions[port]);
    }
    static void paint_pin(QPainter& painter,const QPointF& pin,double radius,bool configuration) {
        if(!configuration){painter.drawEllipse(pin,radius,radius);return;}
        QPolygonF diamond;
        diamond<<pin+QPointF(0,-radius)<<pin+QPointF(radius,0)<<pin+QPointF(0,radius)<<pin+QPointF(-radius,0);
        painter.drawPolygon(diamond);
    }
    static bool selector_selected(const AudioNodeModel& model,QtNodes::PortType side,unsigned port) {
        const auto channels=application::editor_graph::data_outputs(*model.numeric_node()).size();
        const auto input=model.port_id(side,port);
        return model.selected_input()==(channels>1?input/channels:input);
    }
    static void paint_selector_marker(QPainter& painter,const QRectF& button,bool selected) {
        const auto palette=QApplication::palette();
        painter.setPen(QPen(palette.color(QPalette::Mid),1));painter.setBrush(palette.color(selected?QPalette::Highlight:QPalette::Base));
        painter.drawEllipse(QPointF(button.right()+9,button.center().y()),4,4);
    }
    static void paint_selector(QPainter& painter,QtNodes::NodeId id,const EditorNodeGeometry& geometry,unsigned port,const QRectF& button) {
        QStyleOptionButton option;option.rect=button.toAlignedRect();option.palette=QApplication::palette();
        option.fontMetrics=QFontMetrics(painter.font());option.text=geometry.label(id,QtNodes::PortType::In,port);option.state=QStyle::State_Enabled;
        const bool selected=selector_selected(*geometry.model(id),QtNodes::PortType::In,port);
        if(selected)option.state|=QStyle::State_On|QStyle::State_Sunken;else option.state|=QStyle::State_Raised;
        QApplication::style()->drawControl(QStyle::CE_PushButton,&option,&painter);
        paint_selector_marker(painter,button,selected);
    }
    static void paint_port_label(QPainter& painter,QtNodes::NodeId id,const EditorNodeGeometry& geometry,QtNodes::PortType side,unsigned port,const QPointF& pin) {
        painter.setPen(QApplication::palette().color(QPalette::WindowText));
        const QFontMetricsF metrics(painter.font());
        const auto lines=geometry.label(id,side,port).split('\n');
        const double top=pin.y()-metrics.height()*lines.size()/2.0;
        for(int i=0;i<lines.size();++i){
            const double x=side==QtNodes::PortType::Out?geometry.size(id).width()-16-metrics.horizontalAdvance(lines[i]):16.;
            painter.drawText(QPointF(x,top+metrics.ascent()+i*metrics.height()),lines[i]);
        }
    }
    static void paint_port(QPainter& painter,QtNodes::NodeGraphicsObject& node,const EditorNodeGeometry& geometry,QtNodes::PortType side,unsigned port,const QPointF& pin) {
        const bool connected=!node.graphModel().connections(node.nodeId(),side,port).empty();
        const auto palette=QApplication::palette();
        painter.setPen(QPen(palette.color(QPalette::Text),1));painter.setBrush(palette.color(connected?QPalette::Highlight:QPalette::Base));
        auto* delegate=geometry.model(node.nodeId());
        paint_pin(painter,pin,geometry.radius(),delegate && delegate->configuration_role(side,port).has_value());
        const auto button=side==QtNodes::PortType::In?geometry.selectorButtonRect(node.nodeId(),port,&pin):QRectF{};
        if(!button.isEmpty()){paint_selector(painter,node.nodeId(),geometry,port,button);return;}
        paint_port_label(painter,node.nodeId(),geometry,side,port,pin);
    }
    static void paint_bypass(QPainter& painter,const AudioNodeModel& delegate,const QRectF& bypass) {
        if(bypass.isEmpty())return;
        QStyleOptionButton option;option.rect=bypass.toAlignedRect();option.palette=QApplication::palette();
        option.fontMetrics=QFontMetrics(painter.font());option.text=ui::text("Bypass");
        option.state=QStyle::State_Enabled|(delegate.bypassed()?QStyle::State_On|QStyle::State_Sunken:QStyle::State_Off|QStyle::State_Raised);
        QApplication::style()->drawControl(QStyle::CE_PushButton,&option,&painter);
    }
    static void paint_node_controls(QPainter& painter,QtNodes::NodeGraphicsObject& node,const EditorNodeGeometry& geometry) {
        auto* delegate=geometry.model(node.nodeId());if(!delegate)return;
        paint_bypass(painter,*delegate,geometry.bypassRect(node.nodeId()));
        painter.setPen(Qt::NoPen);
        painter.setBrush(QApplication::palette().color(delegate->processing_measured()&&delegate->processing_active()?QPalette::Highlight:QPalette::Mid));
        painter.drawEllipse(QPointF(16,16),4,4);
    }
};
