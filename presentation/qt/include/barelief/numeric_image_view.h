#pragma once
#include <barelief/spectrogram_axis_metadata.h>
#include <barelief/numeric_plot_limits.h>
#include <barelief/numeric_matrix_snapshot.h>
#include <barelief/amplitude_range.h>
#include <barelief/axis_tick_labels.h>
#include <barelief/ui_text.h>
#include <barelief/rendering/latest_preparation.h>
#include <QImage>
#include <barelief/quick2d/plot_model.h>
#include <barelief/quick2d/plot_ticks.h>
#include <QPaintEvent>
#include <QEvent>
#include <QPointer>
#include <QWindowStateChangeEvent>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>

// A bounded GUI projection of [row][column], independent of signal semantics.
// Matrix order is preserved; age_order affects labels only for ring histories.
class NumericImageView final : public QuickPlotWidget {
    Q_OBJECT
public:
    explicit NumericImageView(QWidget* parent=nullptr):QuickPlotWidget(parent) {
        setObjectName("numericImageView");setMinimumSize(160,120);
        connect(&ui::Language::instance(),&ui::Language::changed,this,[this]{refresh_presentation();});
    }
    ~NumericImageView() override {if(preparation_)preparation_->disconnect();}
    void set_matrix(const std::vector<std::vector<float>>& rows,bool age_order=false) {
        set_snapshot(NumericMatrixSnapshot::take(rows),age_order);
    }
    void set_snapshot(NumericMatrixSnapshot snapshot,bool age_order=false) {
        if(!snapshot.empty() && !presentation::NumericPlotLimits::accepts(snapshot.size(),snapshot.front().size()))snapshot.clear();
        const auto dimensions=matrix_dimensions();
        const bool age_changed=age_order_!=age_order;
        data_=std::move(snapshot);age_order_=age_order;
        if(dimensions!=matrix_dimensions() || age_changed)++raster_generation_;
        observe_amplitude();
        rebuild();
    }
    const void* projection_storage_identity() const noexcept {return data_.storage_identity();}
    bool set_axis_metadata(const SpectrogramAxisMetadata& metadata) {
        if(!valid_axis_metadata(metadata))return false;
        if(*source_axes_==metadata)return true;
        const bool scaleChanged=source_axes_->value_scale!=metadata.value_scale;
        source_axes_=std::make_shared<const SpectrogramAxisMetadata>(metadata);
        update_axes();
        if(scaleChanged)rescale_raster();
        else refresh_source_axes();
        emit axis_metadata_changed();return true;
    }
    void set_axis_display_modes(const QString& frequencyMode,const QString& timeMode) {
        frequency_mode_=frequencyMode=="positions"?"positions":"coordinates";
        time_mode_=timeMode=="positions"?"positions":"coordinates";
        update_axes();refresh_presentation();
    }
    void set_projection_status(const QString& status) {if(status_==status)return;status_=status;refresh_presentation();}
    void set_y_range(bool automatic,double minimum,double maximum,double seconds) {
        if(!std::isfinite(minimum) || !std::isfinite(maximum) || minimum>=maximum)return;
        if(automatic && !automatic_)amplitude_.reset();
        automatic_=automatic;minimum_=minimum;maximum_=maximum;interval_=AmplitudeRange::interval(seconds);
        ++raster_generation_;rebuild();
    }
    void set_reverse_axes(bool columns,bool rows) {reverse_columns_=columns;reverse_rows_=rows;refresh_presentation();}
    void set_axis_precision(int precision) {precision_=std::clamp(precision,0,8);refresh_presentation();}
    int axis_precision() const {return precision_;}
    void set_render_visible(bool visible) {
        if(rendering_enabled_!=visible)++raster_generation_;
        QuickPlotWidget::set_render_visible(visible);
        resume_raster();
    }
    QSize matrix_dimensions() const {return {int(data_.empty()?0:data_.front().size()),int(data_.size())};}
    size_t value_count() const {return data_.empty()?0:data_.size()*data_.front().size();}
    float peak_value() const {float peak=0;for(size_t row=0;row<data_.size();++row)for(size_t column=0;column<data_[row].size();++column)peak=std::max(peak,std::abs(data_[row][column]));return peak;}
    bool matrix_sample(size_t row,size_t column,float& value) const {
        if(row>=data_.size() || column>=data_[row].size())return false;value=data_[row][column];return true;
    }
    double row_coordinate(size_t row) const {
        if(row>=data_.size())return std::numeric_limits<double>::quiet_NaN();
        return axes_->age(age_order_?data_.size()-1-row:row);
    }
    const SpectrogramAxisMetadata& axis_metadata() const {return *axes_;}
    const SpectrogramAxisMetadata& source_axis_metadata() const {return *source_axes_;}
    std::pair<double,double> y_range() const {return automatic_?amplitude_.range():std::pair{minimum_,maximum_};}
signals:
    void axis_metadata_changed();
protected:
    void changeEvent(QEvent* event) override {
        QuickPlotWidget::changeEvent(event);
        if(event->type()==QEvent::ParentChange)watch_raster_window();
        if(event->type()==QEvent::PaletteChange){++raster_generation_;rebuild();}
    }
    bool eventFilter(QObject* watched,QEvent* event) override {
        if(watched==raster_window_ && event->type()==QEvent::WindowStateChange)
            raster_window_state_changed(*static_cast<QWindowStateChangeEvent*>(event));
        return QuickPlotWidget::eventFilter(watched,event);
    }
    void showEvent(QShowEvent* event) override {
        QuickPlotWidget::showEvent(event);watch_raster_window();resume_raster();
    }
    void hideEvent(QHideEvent* event) override {
        ++raster_generation_;QuickPlotWidget::hideEvent(event);
    }
    void refresh_presentation() override {
        if(!rendering_enabled_)return;
        const auto& visible_axes=pixels_.isNull()?*axes_:*raster_axes_;
        const auto yt=row_ticks(visible_axes);
        const double left=quickPlotLeftMargin(yt,font(),width());
        const auto xt=column_ticks(left,visible_axes);
        setProperty("columnAxisSections",xt.size()-1);setProperty("timeAxisSections",yt.size()-1);
        publish({{"viewLeft",viewport_.left()},{"viewTop",viewport_.top()},{"viewWidth",viewport_.width()},{"viewHeight",viewport_.height()},{"kind","image"},{"available",!pixels_.isNull()},{"title",status_},{"xTicks",xt},{"yTicks",yt},{"xGrid",quickPlotGrid(xt,grid_x_)},{"yGrid",quickPlotGrid(yt,grid_y_)},
            {"xTitle",axis_title(visible_axes.column_title_key)},{"yTitle",axis_title(visible_axes.time_title_key)},
            {"plotLeft",left},{"reverseX",reverse_columns_},{"reverseY",reverse_rows_}});
    }
private:
    static bool valid_axis_metadata(const SpectrogramAxisMetadata& metadata) {
        if(metadata.ages.size()>presentation::NumericPlotLimits::rows || metadata.row_indices.size()>presentation::NumericPlotLimits::rows || metadata.columns.size()>presentation::NumericPlotLimits::columns)return false;
        const auto finite=[](double value){return std::isfinite(value);};
        return std::all_of(metadata.ages.begin(),metadata.ages.end(),finite) && std::all_of(metadata.columns.begin(),metadata.columns.end(),finite) && std::all_of(metadata.row_indices.begin(),metadata.row_indices.end(),finite);
    }
    void observe_amplitude() {
        if(!automatic_ || data_.empty())return;
        double low=0,high=0;
        for(size_t row=0;row<data_.size();++row)for(size_t column=0;column<data_[row].size();++column) {
            const double value=axes_->value_scale.map(data_[row][column]);
            low=std::min(low,value);high=std::max(high,value);
        }
        amplitude_.observe(low,high,AmplitudeRange::now(),interval_);
    }
    static QString axis_title(const QString& key) {
        auto text=ui::text(key.toUtf8().constData());
        for(const auto* suffix:{" (X)"," (Y)"," (Z)"})if(text.endsWith(suffix)){text.chop(4);break;}
        return text;
    }
    QVariantList row_ticks(const SpectrogramAxisMetadata& axes) const {
        const auto height=pixels_.isNull()?matrix_dimensions().height():pixels_.height();
        const auto last=std::max(0,height-1);
        const bool integral=time_mode_=="positions" || (!axes.time_coordinates && (axes.age_axis || axes.ages.empty()));
        const auto placement=[&](double f){return viewport_.height()==1 && integral && last?std::round(f*double(last))/double(last):f;};
        const auto coordinate=[&](double f) {
            const double index=(viewport_.top()+(reverse_rows_?1-f:f)*viewport_.height())*double(last);
            const bool age_order=pixels_.isNull()?age_order_:raster_age_order_;
            return axes.age(age_order?double(last)-index:index);
        };
        return quickPlotTicks(this->height()-86,font(),precision_,coordinate,false,std::min(32,last),placement,labels_y_);
    }
    QVariantList column_ticks(double left,const SpectrogramAxisMetadata& axes) const {
        const auto width=pixels_.isNull()?matrix_dimensions().width():pixels_.width();
        const auto last=std::max(0,width-1);
        const auto placement=[&](double f){return viewport_.width()==1 && !axes.column_coordinates && last?std::round(f*double(last))/double(last):f;};
        const auto coordinate=[&](double f){return axes.column((viewport_.left()+(reverse_columns_?1-f:f)*viewport_.width())*double(last));};
        return quickPlotTicks(this->width()-left-22,font(),precision_,coordinate,true,std::min(32,last),placement,labels_x_);
    }
    static QRgb pixel(double fraction,const QColor& base,const QColor& accent) {
        return qRgb(qRound(base.red()+(accent.red()-base.red())*fraction),qRound(base.green()+(accent.green()-base.green())*fraction),qRound(base.blue()+(accent.blue()-base.blue())*fraction));
    }
    struct RasterInput {
        NumericMatrixSnapshot data;
        ValueDisplayScale scale;
        std::pair<double,double> bounds;
        QColor base,accent;
    };
    using Axes=std::shared_ptr<const SpectrogramAxisMetadata>;
    struct RasterRequest {
        Axes source_axes;
        std::uint64_t generation,revision;
        bool age_order;
    };
    static void fill_pixel_row(QImage& image,int index,const RasterInput& input) {
        auto* scan=reinterpret_cast<QRgb*>(image.scanLine(index));
        const auto row=input.data[index];
        const auto [low,high]=input.bounds;
        const auto span=std::max(1e-300,high-low);
        for(int column=0;column<image.width();++column) {
            const auto fraction=std::clamp((input.scale.map(row[column])-low)/span,0.,1.);
            scan[column]=pixel(fraction,input.base,input.accent);
        }
    }
    static QImage build_raster(const RasterInput& input) {
        if(input.data.empty() || input.data.front().empty())return {};
        QImage image(int(input.data.front().size()),int(input.data.size()),QImage::Format_RGB32);
        for(int row=0;row<image.height();++row)fill_pixel_row(image,row,input);
        return image;
    }
    struct RasterPreparation {
        struct Receiver {
            std::mutex mutex;
            NumericImageView* view;
            explicit Receiver(NumericImageView* target):view(target){}
            void notify() {
                std::lock_guard lock(mutex);
                if(view)QMetaObject::invokeMethod(view,&NumericImageView::present_raster,Qt::QueuedConnection);
            }
        };
        static void prepare(QImage& result,const RasterInput& input) noexcept {
            try{result=build_raster(input);}catch(...){result={};}
        }
        explicit RasterPreparation(NumericImageView* target):receiver(std::make_shared<Receiver>(target)) {}
        void disconnect() {
            std::lock_guard lock(receiver->mutex);receiver->view=nullptr;
        }
        std::shared_ptr<Receiver> receiver;
        barelief::rendering::LatestPreparation<RasterInput,QImage> worker{prepare,barelief::rendering::PreparationShutdown::Discard};
        std::optional<RasterRequest> active;
    };
    void update_axes() {
        axes_=std::make_shared<const SpectrogramAxisMetadata>(source_axes_->displayed(frequency_mode_,time_mode_));
        update_raster_axes();
    }
    void apply_source_axes_to_current_raster() {
        if(window()->isMinimized() || published_raster_!=requested_raster_ || raster_source_axes_==source_axes_ ||
           raster_source_axes_->value_scale!=source_axes_->value_scale)return;
        raster_source_axes_=source_axes_;raster_axes_=axes_;
        refresh_presentation();
    }
    void refresh_source_axes() {
        if(!prefers_background_raster()){apply_source_axes_to_current_raster();return;}
        if(axes_update_queued_)return;
        // The adapter publishes metadata before the matching snapshot. Give
        // both updates the same GUI turn before relabeling existing pixels.
        axes_update_queued_=QMetaObject::invokeMethod(this,[this]{
            axes_update_queued_=false;apply_source_axes_to_current_raster();
        },Qt::QueuedConnection);
    }
    void rescale_raster() {
        ++raster_generation_;
        amplitude_.reset();observe_amplitude();
        if(!prefers_background_raster()){rebuild();return;}
        // Preserve the established automatic bounds immediately. A caller
        // can set the range or snapshot in this same GUI turn.
        const auto revision=requested_raster_;
        QMetaObject::invokeMethod(this,[this,revision]{
            if(revision==requested_raster_)rebuild();
        },Qt::QueuedConnection);
    }
    void update_raster_axes() {
        raster_axes_=raster_source_axes_==source_axes_?axes_:
            std::make_shared<const SpectrogramAxisMetadata>(raster_source_axes_->displayed(frequency_mode_,time_mode_));
    }
    RasterInput raster_input() const {
        // Use the active shared palette even in a non-activating dock.
        const auto colors=ui::Theme::instance().palette();
        return {data_,axes_->value_scale,y_range(),colors.color(QPalette::Active,QPalette::Base),
            colors.color(QPalette::Active,QPalette::Highlight)};
    }
    RasterRequest raster_request() const {return {source_axes_,raster_generation_,requested_raster_,age_order_};}
    bool prefers_background_raster() const {
        // Keep small previews synchronous. Only RGB32 rasters of at
        // least 256 KiB use the queued handoff.
        return rendering_enabled_ && isVisible() && data_.sample_count()>=65536;
    }
    bool raster_is_exposed() const {
        return rendering_enabled_ && isVisible() && !window()->isMinimized();
    }
    void watch_raster_window() {
        auto* top=window();
        if(raster_window_==top)return;
        if(raster_window_)raster_window_->removeEventFilter(this);
        raster_window_=top;top->installEventFilter(this);
    }
    void raster_window_state_changed(const QWindowStateChangeEvent& event) {
        const bool minimized=raster_window_->isMinimized();
        if(minimized==event.oldState().testFlag(Qt::WindowMinimized))return;
        if(minimized){++raster_generation_;return;}
        QMetaObject::invokeMethod(this,&NumericImageView::resume_raster,Qt::QueuedConnection);
    }
    void publish_raster(QImage image,const RasterRequest& request) {
        pixels_=std::move(image);raster_age_order_=request.age_order;
        raster_source_axes_=request.revision==requested_raster_?source_axes_:request.source_axes;
        update_raster_axes();
        published_raster_=request.revision;publish_image(pixels_);refresh_presentation();
    }
    void rebuild() {++requested_raster_;prepare_pending_raster();}
    void prepare_pending_raster() {
        if(published_raster_==requested_raster_ || window()->isMinimized())return;
        if(!prefers_background_raster()){
            publish_raster(build_raster(raster_input()),raster_request());
            return;
        }
        watch_raster_window();
        submit_raster();
    }
    void resume_raster() {
        if(!raster_is_exposed())return;
        if(published_raster_==requested_raster_){apply_source_axes_to_current_raster();return;}
        prepare_pending_raster();
    }
    void submit_raster() {
        if(!preparation_)preparation_=std::make_unique<RasterPreparation>(this);
        auto& state=*preparation_;
        if(state.active)return;
        // Hold one worker snapshot. data_ itself is the replaceable latest
        // input, so intermediate revisions do not consume additional leases.
        const auto request=raster_request();
        const auto input=raster_input();
        if(state.worker.submit(input,[receiver=state.receiver]{receiver->notify();}))state.active=request;
        else publish_raster(build_raster(input),request);
    }
    void present_raster() {
        auto& state=*preparation_;
        QImage result;
        if(!state.worker.take(result) || !state.active)return;
        const auto request=*state.active;state.active.reset();
        const QPointer<NumericImageView> lifetime(this);
        if(request.generation==raster_generation_ && prefers_background_raster() && raster_is_exposed() &&
           request.revision>published_raster_)publish_raster(std::move(result),request);
        if(lifetime)resume_raster();
    }
    NumericMatrixSnapshot data_;
    Axes source_axes_=std::make_shared<const SpectrogramAxisMetadata>(),axes_=source_axes_;
    Axes raster_source_axes_=source_axes_,raster_axes_=axes_;
    std::unique_ptr<RasterPreparation> preparation_;
    QPointer<QWidget> raster_window_;
    std::uint64_t raster_generation_=0,requested_raster_=0,published_raster_=0;
    bool raster_age_order_=false,axes_update_queued_=false;
    QString frequency_mode_="coordinates",time_mode_="coordinates";
    QImage pixels_;
    QString status_;
    AmplitudeRange amplitude_;
    bool automatic_=true,age_order_=false,reverse_columns_=false,reverse_rows_=false;
    double minimum_=0,maximum_=1,interval_=10;
    int precision_=0;
};
