#include "Studio/Qt/StudioTheme.hpp"

#include <QApplication>
#include <QColor>
#include <QPainter>
#include <QPalette>
#include <QProxyStyle>
#include <QStyleOption>

namespace cn::studio::qt {
namespace {

class StudioStyle final : public QProxyStyle {
public:
    StudioStyle():QProxyStyle("Fusion") {}

    QRect subElementRect(SubElement element,const QStyleOption* option,
                         const QWidget* widget=nullptr) const override {
        auto rect=QProxyStyle::subElementRect(element,option,widget);
        if ((element==SE_TabBarTabLeftButton || element==SE_TabBarTabRightButton) &&
            widget && widget->objectName()=="workspaceTabs" && option && rect.isValid()) {
            const auto band=option->rect.intersected(widget->rect());
            if (band.height()>=rect.height())
                rect.moveTop(band.top()+(band.height()-rect.height())/2);
        }
        return rect;
    }

    void drawControl(ControlElement element,const QStyleOption* option,QPainter* painter,
                     const QWidget* widget=nullptr) const override {
        const auto* tab=qstyleoption_cast<const QStyleOptionTab*>(option);
        if (element!=CE_TabBarTabLabel || !widget || widget->objectName()!="workspaceTabs" ||
            !tab || tab->icon.isNull()) {
            QProxyStyle::drawControl(element,option,painter,widget);
            return;
        }
        auto bold=painter->font();
        bold.setBold(true);
        auto styled=*tab;
        styled.fontMetrics=QFontMetrics(bold,painter->device());
        painter->save();
        painter->setFont(bold);
        QProxyStyle::drawControl(element,&styled,painter,widget);
        painter->restore();
    }

    void drawPrimitive(PrimitiveElement element,const QStyleOption* option,QPainter* painter,
                       const QWidget* widget=nullptr) const override {
        if (element!=PE_IndicatorTabClose) {
            QProxyStyle::drawPrimitive(element,option,painter,widget);
            return;
        }
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const bool hovered=option->state.testFlag(State_MouseOver);
        if (hovered) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(QColor("#515151"));
            painter->drawRoundedRect(option->rect.adjusted(1,1,-1,-1),3,3);
        }
        painter->setPen(QPen(QColor(hovered?"#F2F2F2":"#B4B4B4"),1.25,Qt::SolidLine,Qt::RoundCap));
        const auto center=QRectF(option->rect).center();
        painter->drawLine(center+QPointF(-3,-3),center+QPointF(3,3));
        painter->drawLine(center+QPointF(3,-3),center+QPointF(-3,3));
        painter->restore();
    }
};

}

void applyStudioTheme(QApplication& application) {
    application.setStyle(new StudioStyle);
    QPalette palette;
    palette.setColor(QPalette::Window,QColor("#303030"));
    palette.setColor(QPalette::Base,QColor("#383838"));
    palette.setColor(QPalette::AlternateBase,QColor("#3A3A3A"));
    palette.setColor(QPalette::WindowText,QColor("#DEDEDE"));
    palette.setColor(QPalette::Text,QColor("#DEDEDE"));
    palette.setColor(QPalette::Button,QColor("#424242"));
    palette.setColor(QPalette::ButtonText,QColor("#DEDEDE"));
    palette.setColor(QPalette::PlaceholderText,QColor("#A4A4A4"));
    palette.setColor(QPalette::Light,QColor("#595959"));
    palette.setColor(QPalette::Midlight,QColor("#484848"));
    palette.setColor(QPalette::Mid,QColor("#383838"));
    palette.setColor(QPalette::Dark,QColor("#252525"));
    palette.setColor(QPalette::Shadow,QColor("#202020"));
    palette.setColor(QPalette::Highlight,QColor("#3E5F96"));
    palette.setColor(QPalette::HighlightedText,QColor("#F3F4F7"));
    palette.setColor(QPalette::ToolTipBase,QColor("#434343"));
    palette.setColor(QPalette::ToolTipText,QColor("#EEEEEE"));
    palette.setColor(QPalette::Link,QColor("#92B7EE"));
    for (const auto role : {QPalette::WindowText,QPalette::Text,QPalette::ButtonText})
        palette.setColor(QPalette::Disabled,role,QColor("#909090"));
    application.setPalette(palette);
}

}
