// QingMo - macOS Quick Look 预览生成器（旧式 .qlgenerator，基于 md4c 渲染 Markdown 为 HTML）
//
// 重要说明：
// 1. 本源码仅在 Linux 上按 Quick Look 文档编写，尚未在 macOS 实机编译/运行验证；
// 2. .qlgenerator 自 macOS 10.15 起被 Apple 标记弃用，macOS 15 (Sequoia) 起已不再加载，
//    仅适用于 macOS 10.15 ~ 14；需要 macOS 15+ 时请改用 Quick Look Preview Extension（.appex）；
// 3. 需在 macOS 上使用 Xcode Command Line Tools 的 clang 手动编译为 .qlgenerator，并安装到应用包或 ~/Library/QuickLook。

#import <Foundation/Foundation.h>
#import <QuickLook/QuickLook.h>
#include <string.h>

#include "md4c.h"
#include "md4c-html.h"

// md_html 输出回调：把 HTML 片段追加到 NSMutableData。
static void qingmoAppendHtml(const MD_CHAR* text, MD_SIZE size, void* userData)
{
    NSMutableData* buffer = (__bridge NSMutableData*)userData;
    [buffer appendBytes:text length:(NSUInteger)size];
}

// 生成 HTML 头部样式（浅色/深色自适应，尽量贴近系统 Quick Look 风格）。
static NSString* qingmoHtmlHeader(void)
{
    return @"<!DOCTYPE html><html><head><meta charset=\"utf-8\">"
           @"<style>"
           @"body{font-family:-apple-system,BlinkMacSystemFont,'Helvetica Neue',sans-serif;"
           @"margin:0;padding:24px 32px;line-height:1.6;color:#1f2328;background:#ffffff;}"
           @"h1,h2,h3,h4{line-height:1.25;margin-top:1.2em;margin-bottom:0.6em;}"
           @"h1,h2{border-bottom:1px solid #d0d7de;padding-bottom:0.3em;}"
           @"a{color:#0969da;text-decoration:none;}"
           @"pre{background:#f6f8fa;padding:12px 14px;border-radius:6px;overflow:auto;}"
           @"code{font-family:Menlo,Monaco,monospace;font-size:0.92em;}"
           @"pre code{font-size:0.9em;}"
           @"blockquote{margin:0 0 1em 0;padding:0 1em;color:#57606a;border-left:4px solid #d0d7de;}"
           @"table{border-collapse:collapse;margin:1em 0;}"
           @"th,td{border:1px solid #d0d7de;padding:6px 12px;}"
           @"th{background:#f6f8fa;}"
           @"hr{border:0;border-top:1px solid #d0d7de;margin:1.5em 0;}"
           @"img{max-width:100%;}"
           @"@media (prefers-color-scheme: dark){"
           @"body{background:#0d1117;color:#e6edf3;}h1,h2{border-color:#30363d;}"
           @"a{color:#58a6ff;}pre{background:#161b22;}blockquote{color:#8b949e;border-color:#30363d;}"
           @"th,td{border-color:#30363d;}th{background:#161b22;}hr{border-color:#30363d;}}"
           @"</style></head><body>";
}

// Quick Look 生成器入口：把 Markdown 文件渲染为 HTML 预览。
OSStatus GeneratePreviewForURL(void* thisInterface, QLPreviewRequestRef preview,
                              CFURLRef url, CFStringRef contentTypeUTI,
                              CFDictionaryRef options)
{
    (void)thisInterface;
    (void)contentTypeUTI;
    (void)options;

    @autoreleasepool {
        if (QLPreviewRequestIsCancelled(preview)) {
            return noErr;
        }

        NSURL* fileUrl = (__bridge NSURL*)url;
        NSData* fileData = [NSData dataWithContentsOfURL:fileUrl options:0 error:nil];
        if (fileData == nil) {
            // 读取失败时不抛出异常，让系统回退到默认预览
            return noErr;
        }

        NSMutableData* body = [NSMutableData dataWithCapacity:fileData.length * 2 + 256];
        const unsigned parserFlags = MD_FLAG_TABLES | MD_FLAG_STRIKETHROUGH
                                     | MD_FLAG_TASKLISTS | MD_FLAG_PERMISSIVEURLAUTOLINKS
                                     | MD_FLAG_PERMISSIVEEMAILAUTOLINKS;
        const unsigned rendererFlags = MD_HTML_FLAG_SKIP_UTF8_BOM;
        md_html((const MD_CHAR*)fileData.bytes, (MD_SIZE)fileData.length,
                qingmoAppendHtml, (__bridge void*)body, parserFlags, rendererFlags);

        if (QLPreviewRequestIsCancelled(preview)) {
            return noErr;
        }

        NSMutableData* html = [NSMutableData dataWithCapacity:body.length + 2048];
        NSData* header = [qingmoHtmlHeader() dataUsingEncoding:NSUTF8StringEncoding];
        NSData* footer = [@"</body></html>" dataUsingEncoding:NSUTF8StringEncoding];
        [html appendData:header];
        [html appendData:body];
        [html appendData:footer];

        QLPreviewRequestSetDataRepresentation(preview, (__bridge CFDataRef)html,
                                              CFSTR("public.html"), NULL);
    }
    return noErr;
}

// Quick Look 取消预览回调。
void CancelPreviewGeneration(void* thisInterface, QLPreviewRequestRef preview)
{
    (void)thisInterface;
    (void)preview;
}
