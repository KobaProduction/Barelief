#include <barelief/quick/scene_host.h>
#include <barelief/quick/quick_ui.h>
#include <core/telemetry.h>
#include <atomic>
#include <QVBoxLayout>
#include <QQmlContext>
#include <QQmlEngine>
#include <QPainter>
#include <QQuickItem>
#include <QWindowStateChangeEvent>

namespace ui::quick {
bool native_scene_trace_requested() noexcept {
#if BARELIEF_DEV_TELEMETRY
    static const bool requested=qEnvironmentVariableIntValue("BARELIEF_TRACE_NATIVE_SCENES")==1;
    return requested;
#else
    return false;
#endif
}

#if BARELIEF_DEV_TELEMETRY
namespace {
const char* native_scene_role(const QUrl& source) {
    if(source==QUrl(QStringLiteral("qrc:/common/GraphPanel.qml")))return "sidebar";
    if(source==QUrl(QStringLiteral("qrc:/plots2d/Plot2D.qml")))return "Plot2D";
    if(source==QUrl(QStringLiteral("qrc:/surface3d/SurfaceView.qml")))return "Surface3D";
    return nullptr;
}
void native_scene_marker(const ___tracy_source_location_data& marker,const QByteArray& identity) {
    core::telemetry::Zone zone(marker);
    zone.text(identity.constData(),identity.size());
}
void bind_native_first_frame(QQuickView& view,const QByteArray& identity) {
    constexpr auto once=Qt::ConnectionType(Qt::DirectConnection | Qt::SingleShotConnection);
    // Qt emits these from the renderer in its threaded loop. The callbacks
    // use an owned immutable label and never access the view or its model.
    QObject::connect(&view,&QQuickWindow::sceneGraphInitialized,&view,[identity]{
        static const ___tracy_source_location_data marker{"Native Quick scene graph initialized",__func__,__FILE__,__LINE__,0};
        native_scene_marker(marker,identity);
    },once);
    QObject::connect(&view,&QQuickWindow::beforeSynchronizing,&view,[identity]{
        static const ___tracy_source_location_data marker{"Native Quick first sync begin",__func__,__FILE__,__LINE__,0};
        native_scene_marker(marker,identity);
    },once);
    QObject::connect(&view,&QQuickWindow::afterSynchronizing,&view,[identity]{
        static const ___tracy_source_location_data marker{"Native Quick first sync end",__func__,__FILE__,__LINE__,0};
        native_scene_marker(marker,identity);
    },once);
    QObject::connect(&view,&QQuickWindow::afterFrameEnd,&view,[identity]{
        static const ___tracy_source_location_data marker{"Native Quick first frame-end signal",__func__,__FILE__,__LINE__,0};
        native_scene_marker(marker,identity);
    },once);
}
QByteArray identify_native_scene(QQuickView& view,const QUrl& source) {
    const auto* role=native_scene_role(source);
    if(!role)return {};
    auto identity=view.property(native_scene_trace_property).toByteArray();
    if(!identity.isEmpty())return identity;
    static std::atomic_uint64_t next_id{1};
    identity=QByteArray(role)+'#'+QByteArray::number(qulonglong(next_id.fetch_add(1,std::memory_order_relaxed)));
    view.setProperty(native_scene_trace_property,identity);
    bind_native_first_frame(view,identity);
    return identity;
}
void load_native_scene(QQuickView& view,const QUrl& source) {
    const auto identity=native_scene_trace_requested()?identify_native_scene(view,source):QByteArray{};
    if(identity.isEmpty()){view.setSource(source);return;}
    static const ___tracy_source_location_data marker{"Native Quick setSource",__func__,__FILE__,__LINE__,0};
    core::telemetry::Zone zone(marker);
    zone.text(identity.constData(),identity.size());
    view.setSource(source);
}
void trace_native_ready(const QQuickView& view) {
    if(!native_scene_trace_requested() || !view.rootObject())return;
    const auto identity=view.property(native_scene_trace_property).toByteArray();
    if(identity.isEmpty())return;
    static const ___tracy_source_location_data marker{"Native Quick QML ready",__func__,__FILE__,__LINE__,0};
    native_scene_marker(marker,identity);
}
}
#endif
void SceneHost::createNativeScene(){
    view_=new QQuickView;
    view_->setResizeMode(QQuickView::SizeRootObjectToView);
    view_->setFormat(QSurfaceFormat::defaultFormat());
    container_=QWidget::createWindowContainer(view_,this);
    container_->hide();
    installNativeUiBridge();
    connect(view_,&QQuickView::statusChanged,this,&SceneHost::nativeStatusChanged);
}
void SceneHost::nativeStatusChanged(QQuickView::Status state) {
#if BARELIEF_DEV_TELEMETRY
    if(state==QQuickView::Ready)trace_native_ready(*view_);
#endif
    if(state==QQuickView::Error){
        QStringList messages;
        const auto failures=errors();
        for(const auto& error:failures)messages.append(error.toString());
        setProperty("qmlErrors",messages);
    }
    updateNativeVisibility();
}
void SceneHost::installNativeUiBridge(){
    auto* bridge=new UiBridge(view_);
    rootContext()->setContextProperty("quickUi",bridge);
    const auto refresh=[this,bridge]{view_->setColor(bridge->palette().value("window").value<QColor>());};
    refresh();
    connect(bridge,&UiBridge::changed,this,refresh);
}
void SceneHost::createTextureScene(){
    widget_=new QQuickWidget(this);widget_->setObjectName("plotTextureHost");install(widget_);container_=widget_;
}
SceneHost::SceneHost(presentation::PlotHost kind,QWidget* parent):QWidget(parent){
    configure();auto* layout=new QVBoxLayout(this);layout->setContentsMargins(0,0,0,0);
    if(kind==presentation::PlotHost::NativeWindow)createNativeScene();else createTextureScene();
    layout->addWidget(container_);
}
SceneHost::~SceneHost() {
    destroyScene();
}
void SceneHost::destroyScene() {
    if(!container_)return;
    // Destroy the render scene before its model/bridge owner is torn down.
    setSource({});
    delete container_;
    container_=nullptr;view_=nullptr;widget_=nullptr;
}
QQuickWindow* SceneHost::quickWindow() const {return view_?view_:widget_->quickWindow();}
QQuickItem* SceneHost::rootObject() const {return view_?view_->rootObject():widget_->rootObject();}
QQmlEngine* SceneHost::engine() const {return view_?view_->engine():widget_->engine();}
QQmlContext* SceneHost::rootContext() const {return view_?view_->rootContext():widget_->rootContext();}
QQuickWidget::Status SceneHost::status() const {return view_?QQuickWidget::Status(view_->status()):widget_->status();}
QList<QQmlError> SceneHost::errors() const {return view_?view_->errors():widget_->errors();}
void SceneHost::setSource(const QUrl& source){
    if(view_){
        container_->hide();
#if BARELIEF_DEV_TELEMETRY
        load_native_scene(*view_,source);
#else
        view_->setSource(source);
#endif
        // QQuickView need not emit statusChanged for Null or Loading.
        updateNativeVisibility();
    }else widget_->setSource(source);
    QStringList messages;const auto failures=errors();for(const auto& error:failures)messages.append(error.toString());setProperty("qmlErrors",messages);
}
void SceneHost::setFormat(const QSurfaceFormat& format){if(view_)view_->setFormat(format);else widget_->setFormat(format);}
QSurfaceFormat SceneHost::format() const {return view_?view_->format():widget_->format();}
QImage SceneHost::grabFramebuffer() const {return view_?view_->grabWindow():widget_->grabFramebuffer();}
void SceneHost::setSceneEnabled(bool enabled){
    scene_enabled_=enabled;
    setUpdatesEnabled(enabled);
    container_->setUpdatesEnabled(enabled);
    if(view_)updateNativeVisibility();else container_->setVisible(enabled);
}
bool SceneHost::canExposeNativeScene() const {
    return view_ && scene_enabled_ && host_shown_ && isVisible() && !window()->isMinimized() &&
        view_->status()==QQuickView::Ready && view_->rootObject();
}
void SceneHost::updateNativeVisibility(){
    if(!view_)return;
    if(!canExposeNativeScene()){container_->hide();return;}
    if(!container_->isHidden() || native_reveal_queued_)return;
    native_reveal_queued_=true;
    // Docking can send multiple show events while applying one tab selection.
    // Exposing a native Quick window can synchronously initialize its graphics.
    QMetaObject::invokeMethod(this,[this]{
        native_reveal_queued_=false;
        if(canExposeNativeScene())container_->show();
    },Qt::QueuedConnection);
}
void SceneHost::watchNativeWindowState(){
    if(!view_)return;
    auto* top=window();
    if(native_top_level_==top)return;
    if(native_top_level_)native_top_level_->removeEventFilter(this);
    native_top_level_=top;
    top->installEventFilter(this);
}
bool SceneHost::eventFilter(QObject* watched,QEvent* event){
    if(watched==native_top_level_ && event->type()==QEvent::WindowStateChange){
        const auto* change=static_cast<QWindowStateChangeEvent*>(event);
        const bool minimized=native_top_level_->isMinimized();
        if(minimized!=change->oldState().testFlag(Qt::WindowMinimized)){
            // Qt may deliver Show while still minimized and omit it on restore.
            host_shown_=isVisible() && !minimized;
            updateNativeVisibility();
        }
    }
    return QWidget::eventFilter(watched,event);
}
void SceneHost::showEvent(QShowEvent* event){
    QWidget::showEvent(event);
    host_shown_=true;
    watchNativeWindowState();
    updateNativeVisibility();
}
void SceneHost::hideEvent(QHideEvent* event){
    host_shown_=false;
    updateNativeVisibility();
    QWidget::hideEvent(event);
}
void SceneHost::paintEvent(QPaintEvent*) {QPainter painter(this);painter.fillRect(rect(),palette().brush(QPalette::Base));}
}
