#pragma once

#include <QJsonObject>
#include <QTranslator>

#include <array>

namespace cn::studio::qt {

struct StudioLanguage {
    const char* code;
    const char* name;
    const char* flag;
};

inline constexpr std::array studioLanguages{
    StudioLanguage{"en","English","gb"},
    StudioLanguage{"ru","Русский","ru"},
    StudioLanguage{"es","Español","es"},
    StudioLanguage{"fr","Français","fr"},
    StudioLanguage{"de","Deutsch","de"},
};

const StudioLanguage& studioLanguage(const QString& code);
QString studioDiagnostic(const char* detail);

class StudioTranslator final : public QTranslator {
public:
    StudioTranslator();
    void setLanguage(const QString& language);
    QString translate(const char* context,const char* sourceText,
                      const char* disambiguation=nullptr,int n=-1) const override;
    bool isEmpty() const override;

private:
    const QJsonObject english_;
    QJsonObject selected_;
};

}
