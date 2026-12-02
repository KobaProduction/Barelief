#pragma once
#include <QWidget>
#include <QQuickWidget>
#include <QQuickView>
#include <QPointer>
#include <barelief/render_preparation_policy.h>

namespace ui::quick {
// Internal label shared by the native host and the development Qt event trace.
inline constexpr char native_scene_trace_property[] = "bareliefNativeSceneTrace";
bool native_scene_trace_requested() noexcept;

// QWidget layout boundary around a Quick scene. Numeric models and renderers
// never depend on whether the scene uses a native window or a texture widget.
class SceneHost : public QWidget {
    Q_OBJECT
public:
    explicit SceneHost(presentation::PlotHost kind, QWidget* parent = nullptr);
    ~SceneHost() override;
    QQuickWindow* quickWindow() const;
    QQuickItem* rootObject() const;
    QQmlEngine* engine() const;
    QQmlContext* rootContext() const;
    QQuickWidget::Status status() const;
    QList<QQmlError> errors() const;
    void setSource(const QUrl& source);
    void setFormat(const QSurfaceFormat& format);
    QSurfaceFormat format() const;
    QImage grabFramebuffer() const;
    bool nativeWindow() const { return view_ != nullptr; }
    void setSceneEnabled(bool enabled);
protected:
    // Derived scene owners call this before their callback state is destroyed.
    // Deleting a native container also joins its Quick rendering lifetime.
    void destroyScene();
    bool eventFilter(QObject*,QEvent*) override;
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;
    void paintEvent(QPaintEvent*) override;
private:
    void createNativeScene();
    void installNativeUiBridge();
    void nativeStatusChanged(QQuickView::Status state);
    void createTextureScene();
    void watchNativeWindowState();
    void updateNativeVisibility();
    bool canExposeNativeScene() const;
    QQuickWidget* widget_ = nullptr;
    QQuickView* view_ = nullptr;
    QWidget* container_ = nullptr;
    QPointer<QWidget> native_top_level_;
    bool scene_enabled_ = true;
    bool host_shown_ = false;
    bool native_reveal_queued_ = false;
};
// Read-only scene access for telemetry and own-renderer captures. Accepts both
// hosted plots and existing Quick texture views (settings and surface3D).
class SceneReference {
public:
    SceneReference(QWidget* owner = nullptr):owner_(owner){}
    explicit operator bool() const {return owner_ && (host() || texture());}
    SceneReference* operator->(){return this;}
    const SceneReference* operator->() const {return this;}
    QWidget* owner() const {return owner_;}
    QQuickWindow* quickWindow() const {return host()?host()->quickWindow():texture()->quickWindow();}
    QQuickItem* rootObject() const {return host()?host()->rootObject():texture()->rootObject();}
    QQuickWidget::Status status() const {return host()?host()->status():texture()->status();}
    QImage grabFramebuffer() const {return host()?host()->grabFramebuffer():texture()->grabFramebuffer();}
    QSize size() const {return owner_->size();}
    bool isVisible() const {return owner_ && owner_->isVisible();}
private:
    SceneHost* host() const {return qobject_cast<SceneHost*>(owner_.data());}
    QQuickWidget* texture() const {return qobject_cast<QQuickWidget*>(owner_.data());}
    QPointer<QWidget> owner_;
};
}
