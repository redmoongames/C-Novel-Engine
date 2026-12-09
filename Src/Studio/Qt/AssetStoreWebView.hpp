#pragma once

#include <QWidget>
#include <functional>
#include <memory>

class QJsonObject;
class QUrl;

namespace cn::studio::qt {

class AssetStoreWebView final : public QWidget {
public:
    explicit AssetStoreWebView(const QUrl& entry, QWidget* parent);
    ~AssetStoreWebView() override;

    void load();
    void present(const QJsonObject& data);
    std::function<void(const QString&,const QString&)> onAction;
    std::function<void()> onLoadFailed;

private:
    struct Native;
    std::unique_ptr<Native> native_;
};

}
