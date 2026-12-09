#include "Studio/Qt/StudioTranslator.hpp"

#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <QLocale>

#include <algorithm>

namespace cn::studio::qt {
namespace {

QJsonObject readCatalog(const QString& language) {
    QFile catalog(":/studio/Translations/"+language+".json");
    const auto translations=catalog.open(QIODevice::ReadOnly)
        ?QJsonDocument::fromJson(catalog.readAll()).object():QJsonObject{};
    if (translations.isEmpty()) qWarning("Could not load the Studio translation catalog for %s",qPrintable(language));
    return translations;
}

}

const StudioLanguage& studioLanguage(const QString& code) {
    const auto found=std::ranges::find_if(studioLanguages,[&](const auto& language){ return code==language.code; });
    return found==studioLanguages.end()?studioLanguages.front():*found;
}

StudioTranslator::StudioTranslator():english_(readCatalog("en")) {}

void StudioTranslator::setLanguage(const QString& language) {
    QCoreApplication::removeTranslator(this);
    const QString code=studioLanguage(language).code;
    QLocale::setDefault(QLocale(code));
    selected_={};
    if (code=="ru") return;
    if (code!="en") selected_=readCatalog(code);
    QCoreApplication::installTranslator(this);
}

// Studio widgets share inherited Qt translation contexts. Index their labels
// by source text so a caption can move between widgets.
QString StudioTranslator::translate(const char*,const char* sourceText,const char*,int) const {
    const auto key=QString::fromUtf8(sourceText);
    const auto translation=selected_.value(key);
    return translation.isString()?translation.toString():english_.value(key).toString();
}

bool StudioTranslator::isEmpty() const {
    return english_.isEmpty() && selected_.isEmpty();
}

}
