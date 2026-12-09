#include "Studio/Qt/AssetStoreWebView.hpp"
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>
#import <WebKit/WebKit.h>

using cn::studio::qt::AssetStoreWebView;

@interface CNEAssetStoreDelegate : NSObject<WKNavigationDelegate,WKScriptMessageHandler> {
    @public AssetStoreWebView* owner;
}
@property(nonatomic,copy) NSURL* entry;
@end

@implementation CNEAssetStoreDelegate
- (BOOL)isBundledPage:(NSURL*)url {
    return self.entry.isFileURL && url.isFileURL && [url.path isEqualToString:self.entry.path];
}

- (void)webView:(WKWebView*)view decidePolicyForNavigationAction:(WKNavigationAction*)action
    decisionHandler:(void (^)(WKNavigationActionPolicy))decide {
    NSURL* url=action.request.URL;
    const bool sameWebsite=[self.entry.scheme isEqualToString:@"https"] && [url.scheme isEqualToString:@"https"] &&
        [self.entry.host isEqualToString:url.host] && (self.entry.port ?: @443).intValue==(url.port ?: @443).intValue;
    decide(action.targetFrame.isMainFrame && ([self isBundledPage:url] || sameWebsite)
        ? WKNavigationActionPolicyAllow : WKNavigationActionPolicyCancel);
}

- (void)userContentController:(WKUserContentController*)controller didReceiveScriptMessage:(WKScriptMessage*)message {
    if (!owner || !owner->onAction || !message.frameInfo.isMainFrame ||
        ![self isBundledPage:message.frameInfo.request.URL] ||
        ![message.body isKindOfClass:NSDictionary.class]) return;
    NSDictionary* body=message.body;
    NSString* action=body[@"action"];
    NSString* key=body[@"key"];
    if ([action isKindOfClass:NSString.class] && [key isKindOfClass:NSString.class])
        owner->onAction(QString::fromNSString(action),QString::fromNSString(key));
}

- (void)webView:(WKWebView*)view didFailProvisionalNavigation:(WKNavigation*)navigation withError:(NSError*)error {
    if (owner && owner->onLoadFailed && error.code!=NSURLErrorCancelled) owner->onLoadFailed();
}

- (void)webView:(WKWebView*)view didFailNavigation:(WKNavigation*)navigation withError:(NSError*)error {
    if (owner && owner->onLoadFailed && error.code!=NSURLErrorCancelled) owner->onLoadFailed();
}

- (void)webViewWebContentProcessDidTerminate:(WKWebView*)view {
    if (owner && owner->onLoadFailed) owner->onLoadFailed();
}
@end

namespace cn::studio::qt {

struct AssetStoreWebView::Native {
    WKWebView* view;
    CNEAssetStoreDelegate* delegate;
};

AssetStoreWebView::AssetStoreWebView(const QUrl& entry,QWidget* parent)
    :QWidget(parent),native_(std::make_unique<Native>()) {
    setObjectName("assetStoreWebView");
    setAttribute(Qt::WA_DontCreateNativeAncestors);
    setAttribute(Qt::WA_NativeWindow);
    auto* host=(__bridge NSView*)reinterpret_cast<void*>(winId());
    native_->delegate=[CNEAssetStoreDelegate new];
    native_->delegate->owner=this;
    native_->delegate.entry=entry.toNSURL();

    auto* config=[WKWebViewConfiguration new];
    config.websiteDataStore=WKWebsiteDataStore.nonPersistentDataStore;
    if (entry.isLocalFile()) [config.userContentController addScriptMessageHandler:native_->delegate name:@"assetStore"];
    native_->view=[[WKWebView alloc] initWithFrame:host.bounds configuration:config];
    native_->view.navigationDelegate=native_->delegate;
    native_->view.autoresizingMask=NSViewWidthSizable|NSViewHeightSizable;
    [host addSubview:native_->view];
}

AssetStoreWebView::~AssetStoreWebView() {
    native_->delegate->owner=nullptr;
    native_->view.navigationDelegate=nil;
    [native_->view.configuration.userContentController removeScriptMessageHandlerForName:@"assetStore"];
    [native_->view removeFromSuperview];
}

void AssetStoreWebView::load() {
    NSURL* entry=native_->delegate.entry;
    if (entry.isFileURL) {
        [native_->view loadFileURL:entry allowingReadAccessToURL:entry.URLByDeletingLastPathComponent];
    } else {
        [native_->view loadRequest:[NSURLRequest requestWithURL:entry]];
    }
}

void AssetStoreWebView::present(const QJsonObject& data) {
    const auto json=QString::fromUtf8(QJsonDocument(data).toJson(QJsonDocument::Compact));
    const auto script=QStringLiteral("window.cnovelsStore?.present(%1)").arg(json);
    [native_->view evaluateJavaScript:script.toNSString() completionHandler:nil];
}

}
