/* webconf_page.h —— T5:内嵌单页配网页面( captive portal )。
 *
 * 以 C 字符串宏(而非 EMBED_FILES)内嵌:页面与占位符集中在单一头文件,
 * 无外部 CSS/JS/图片,适配 iOS CNA 迷你 WebView。唯一动态内容是模板中的
 * __NICK__ 占位符,mahjong_webconf.c 在 GET / 时以当前昵称替换(UTF-8
 * 昵称 ≤15 字节,合法且无需 HTML 转义:白名单 [A-Za-z0-9-] 与 CJK 均无
 * < > & ' " 等敏感字符)。
 * T4/D4:输入放行中文;maxlength 由 JS 按 UTF-8 字节计数(≤15 字节,
 * TextEncoder),浏览器原 maxlength 按字符计数挡不住 6+ 汉字,弃用。
 * 页面含中文提示文案,文件为 UTF-8(手机端渲染,不进设备字体清单)。
 */
#pragma once

#define WEBCONF_PAGE_NICK_TOKEN "__NICK__"

/* GET / 主页面(非 printf 格式串,可安全含 %)。 */
#define WEBCONF_PAGE_HTML                                          \
    "<!DOCTYPE html><html><head>"                                  \
    "<meta charset=\"utf-8\">"                                     \
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">" \
    "<title>Mahjong Score</title>"                                 \
    "<style>"                                                      \
    "body{font-family:-apple-system,sans-serif;background:#f2f3f7;color:#222;" \
    "margin:0 auto;padding:24px;max-width:420px}"                  \
    "h1{font-size:20px;margin:0 0 8px}"                            \
    "p{font-size:14px;color:#555;margin:8px 0}"                    \
    "input[type=text]{width:100%;box-sizing:border-box;font-size:22px;" \
    "padding:12px;margin-top:12px;"                                \
    "border:1px solid #bbb;border-radius:10px}"                    \
    "button{width:100%;margin-top:14px;font-size:18px;padding:14px;" \
    "background:#2f6fdb;color:#fff;border:0;border-radius:10px}"   \
    ".rule{font-size:12px;color:#888}"                             \
    "</style></head><body>"                                        \
    "<h1>Mahjong Score - Nickname</h1>"                            \
    "<p>Current nickname: <b>" WEBCONF_PAGE_NICK_TOKEN "</b></p>"  \
    "<form method=\"POST\" action=\"/save\">"                      \
    "<input type=\"text\" name=\"name\" placeholder=\"东风ABC\"" \
    " autocomplete=\"off\" required>" \
    "<button type=\"submit\">Save nickname</button>"               \
    "</form>"                                                      \
    "<p class=\"rule\" id=\"rule\">支持中文,最长 5 个汉字或 8 个字母(共 15 字节)。</p>" \
    "<script>"                                                     \
    "var fm=document.querySelector('form');"                      \
    "fm.addEventListener('submit',function(e){"                   \
    "var v=fm.querySelector('input[name=name]').value;"           \
    "if(new TextEncoder().encode(v).length>15){"                  \
    "e.preventDefault();"                                          \
    "var r=document.getElementById('rule');"                      \
    "r.textContent='太长:最多 15 字节(5 个汉字)。';"          \
    "r.style.color='#b00020';"                                     \
    "}});"                                                         \
    "</script>"                                                    \
    "</body></html>" // glyph-check: ignore

/* POST /save 成功页(snprintf 格式串,含一个 %s = 新昵称)。 */
#define WEBCONF_PAGE_SUCCESS                                       \
    "<!DOCTYPE html><html><head>"                                  \
    "<meta charset=\"utf-8\">"                                     \
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">" \
    "<title>Saved</title>"                                         \
    "<style>body{font-family:sans-serif;background:#f2f3f7;color:#222;" \
    "text-align:center;padding:48px 24px}h1{color:#1c7c3c;font-size:22px}" \
    "p{font-size:16px}a{font-size:16px;color:#2f6fdb}</style></head><body>" \
    "<h1>Saved</h1><p>New nickname: <b>%s</b></p>"                 \
    "<p><a href=\"/\">Back</a></p></body></html>"

/* POST /save 输入非法(纯文本发送,可安全含 %)。 */
#define WEBCONF_PAGE_ERROR                                         \
    "<!DOCTYPE html><html><head>"                                  \
    "<meta charset=\"utf-8\">"                                     \
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">" \
    "<title>Invalid</title>"                                       \
    "<style>body{font-family:sans-serif;background:#f2f3f7;color:#222;" \
    "text-align:center;padding:48px 24px}h1{color:#b00020;font-size:22px}" \
    "p{font-size:15px}a{font-size:16px;color:#2f6fdb}</style></head><body>" \
    "<h1>Invalid nickname</h1>"                                    \
    "<p>仅限中文、字母 A-Z a-z、数字 0-9 与连字符 - ,最长 15 字节(5 个汉字)。</p>" \
    "<p><a href=\"/\">Back</a></p></body></html>" // glyph-check: ignore

/* POST /save 持久化失败(未注册 save 钩子或钩子失败)。 */
#define WEBCONF_PAGE_ERROR_STORAGE                                 \
    "<!DOCTYPE html><html><head>"                                  \
    "<meta charset=\"utf-8\">"                                     \
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">" \
    "<title>Not saved</title>"                                     \
    "<style>body{font-family:sans-serif;background:#f2f3f7;color:#222;" \
    "text-align:center;padding:48px 24px}h1{color:#b00020;font-size:22px}" \
    "p{font-size:15px}a{font-size:16px;color:#2f6fdb}</style></head><body>" \
    "<h1>Could not save</h1>"                                      \
    "<p>Storage unavailable, please try again.</p>"                \
    "<p><a href=\"/\">Back</a></p></body></html>"
