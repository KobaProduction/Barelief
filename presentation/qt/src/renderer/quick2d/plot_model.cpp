#include <barelief/plot_viewport.h>
#include <barelief/quick2d/plot_model.h>
#include <barelief/quick/quick_ui.h>
#include <barelief/ui_text.h>
#include <barelief/render_preparation_policy.h>
#include <core/telemetry.h>
#include <QQmlEngine>
#include <QQmlContext>
#include <QQuickImageProvider>
#include <QEvent>
#include <QResizeEvent>
#include <QQuickWindow>
#include <algorithm>
#include <cmath>

void QuickPlotModel::publishVector(QVariantMap state,QPolygonF points) {
    // Same viewport budget as the projection adapter; malformed external
    // snapshots clear the series instead of retaining stale geometry.
    if(points.size()>4098)points.clear();
    const auto finite=[](const QPointF& p){return std::isfinite(p.x())&&std::isfinite(p.y());};
    if(!std::all_of(points.cbegin(),points.cend(),finite))
        points.erase(std::remove_if(points.begin(),points.end(),[&](const QPointF& p){return !finite(p);}),points.end());
    state.remove(QStringLiteral("points"));
    vector_points_=std::move(points);typed_vector_=true;
    publishState(std::move(state));
}

class QuickPlotWidget::ImageProvider final : public QQuickImageProvider {
public:
    ImageProvider():QQuickImageProvider(QQuickImageProvider::Image){}
    QImage pixels;
    QImage requestImage(const QString&,QSize* size,const QSize&) override {
        if(size)*size=pixels.size();return pixels;
    }
};
QuickPlotWidget::QuickPlotWidget(QWidget* parent):QuickPlotWidget(presentation::RenderPreparationPolicy::plot_host,parent) {}
void QuickPlotWidget::bindNavigation(){
    connect(model_,&QuickPlotModel::navigationRequested,this,[this](const QString& action,double x,double y,double amount,int axes){
        const auto state=model_->state();if(state.value("kind")!="vector" && state.value("kind")!="image")return;
        viewport_=navigatePlotViewport(viewport_,action,x,y,amount,axes,state.value("reverseX").toBool(),state.value("reverseY").toBool()^(state.value("kind")=="vector"));
        refresh_presentation();
    });
}
void QuickPlotWidget::bindRenderTelemetry(){
    connect(quickWindow(),&QQuickWindow::afterRendering,this,[this]{rendered_frames_.fetch_add(1,std::memory_order_relaxed);},Qt::DirectConnection);
    connect(quickWindow(),&QQuickWindow::beforeSynchronizing,this,[this]{
        synchronized_token_.store(submission_token_.load(std::memory_order_acquire),std::memory_order_release);
    },Qt::DirectConnection);
    connect(quickWindow(),&QQuickWindow::afterRendering,this,[this]{
        const auto token=synchronized_token_.load(std::memory_order_acquire);
        if(token && reported_token_.exchange(token,std::memory_order_acq_rel)!=token)QMetaObject::invokeMethod(this,[this,token]{frame_completed(token);},Qt::QueuedConnection);
    },Qt::DirectConnection);
}
void QuickPlotWidget::bindFrameRate(){
    fps_timer_.setInterval(500);
    connect(&fps_timer_,&QTimer::timeout,this,[this]{
        const auto frames=rendered_frames_.load(std::memory_order_relaxed);const auto elapsed=fps_clock_.nsecsElapsed();
        fps_clock_.restart();rendered_fps_=elapsed>0?qreal(frames-sampled_frames_)*1e9/qreal(elapsed):0;sampled_frames_=frames;
    });
}
void QuickPlotWidget::scheduleSceneLoad() {
    if(provider_ || scene_load_pending_ || !rendering_enabled_ || !isVisible())return;
    scene_load_pending_=true;
    // Restoring the workspace can briefly show tabs before the final selection.
    QTimer::singleShot(0,this,&QuickPlotWidget::loadVisibleScene);
}
void QuickPlotWidget::loadVisibleScene(){
    scene_load_pending_=false;
    if(provider_ || !rendering_enabled_ || !isVisible())return;
    BARELIEF_PROFILE_FUNCTION();
    provider_=new ImageProvider;
    provider_->pixels=std::move(pending_image_);
    engine()->addImageProvider(QStringLiteral("numeric"),provider_);
    rootContext()->setContextProperty("graphModel",model_);
    bindRenderTelemetry();
    resetFrameRate();fps_timer_.start();
    setSource(QUrl(QStringLiteral("qrc:/plots2d/Plot2D.qml")));
}
QuickPlotWidget::QuickPlotWidget(presentation::PlotHost kind,QWidget* parent):ui::quick::SceneHost(kind,parent),model_(new QuickPlotModel(this)){
    bindNavigation();bindFrameRate();
    connect(&ui::Language::instance(),&ui::Language::changed,this,[this]{refresh_presentation();});
    connect(&ui::Theme::instance(),&ui::Theme::changed,this,[this]{refresh_presentation();});
}
QuickPlotWidget::~QuickPlotWidget() {
    // Dispose bindings while their model and shared UI context are alive.
    fps_timer_.stop();
    disconnect(quickWindow(),nullptr,this,nullptr);
    destroyScene();
}
void QuickPlotWidget::set_render_visible(bool visible) {
    if(rendering_enabled_!=visible){
        resetFrameRate();
        if(visible && provider_ && isVisible())fps_timer_.start();else fps_timer_.stop();
    }
    rendering_enabled_=visible;setSceneEnabled(visible);
    if(visible){scheduleSceneLoad();refresh_presentation();}
}
void QuickPlotWidget::resetFrameRate() {
    rendered_fps_=0;
    sampled_frames_=rendered_frames_.load(std::memory_order_relaxed);
    fps_clock_.start();
}
void QuickPlotWidget::showEvent(QShowEvent* event) {
    SceneHost::showEvent(event);
    if(provider_ && rendering_enabled_){resetFrameRate();fps_timer_.start();}
    scheduleSceneLoad();
}
void QuickPlotWidget::hideEvent(QHideEvent* event) {
    fps_timer_.stop();
    SceneHost::hideEvent(event);
}
void QuickPlotWidget::publish(QVariantMap state) {
    if(!image_url_.isEmpty())state["imageSource"]=image_url_;
    model_->publish(std::move(state));
}
void QuickPlotWidget::publish_image(const QImage& image) {
    if(provider_)provider_->pixels=image;else pending_image_=image;
    image_url_=QStringLiteral("image://numeric/%1").arg(++image_revision_);
}
QImage QuickPlotWidget::numeric_raster() const {return provider_?provider_->pixels:pending_image_;}
void QuickPlotWidget::changeEvent(QEvent* event) {
    QWidget::changeEvent(event);
    if(event->type()==QEvent::PaletteChange)refresh_presentation();
}
void QuickPlotWidget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);refresh_presentation();
}
