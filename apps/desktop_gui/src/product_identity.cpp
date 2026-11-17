#include <core_app/product_identity.h>
#include <QResource>
#include <QPainter>
#include <QSvgRenderer>

// Explicit initialization retains resources when linked from the static composition library.
static void initialize_product_resources() {
    Q_INIT_RESOURCE(barelief_branding);
    Q_INIT_RESOURCE(barelief_licenses);
#if defined(BARELIEF_RHYTHM_REFERENCE_GUI)
    Q_INIT_RESOURCE(barelief_pffft_licenses);
#endif
#if defined(BARELIEF_MIR_PREPARED_OPERATIONS)
    Q_INIT_RESOURCE(barelief_mir_prepared_licenses);
#endif
}
void barelief::initialize_resources() {
    initialize_product_resources();
}
QIcon barelief::application_icon() {
    QSvgRenderer renderer(QStringLiteral(":/barelief/barelief.svg"));
    QIcon icon;
    for(const auto size:{16,20,24,32,40,48,64,96,128,256,512}){
        QPixmap image(size,size);image.fill(Qt::transparent);
        QPainter painter(&image);renderer.render(&painter);painter.end();
        icon.addPixmap(image);
    }
    return icon;
}
