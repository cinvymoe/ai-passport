#pragma once

/*
 * Self-contained Chinese Wi-Fi provisioning pages for the SoftAP captive
 * portal. Kept in rodata so the HTTP server can send them without allocating
 * a page buffer per request.
 */

#define VOICE_WEB_PAGE_INDEX_HEAD \
    "<!DOCTYPE html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">" \
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no\">" \
    "<title>AI 语音机器人配网</title><style>" \
    "*{box-sizing:border-box}" \
    "body{margin:0;font-family:-apple-system,BlinkMacSystemFont,\"Segoe UI\",Roboto,\"PingFang SC\",\"Microsoft YaHei\",sans-serif;background:#eef3f8;color:#1f2937}" \
    ".wrap{max-width:420px;margin:0 auto;padding:26px 16px}" \
    ".card{background:#fff;border-radius:16px;padding:22px 18px;box-shadow:0 8px 28px rgba(15,23,42,.08)}" \
    "h1{font-size:22px;margin:0 0 8px}" \
    "p.sub{margin:0 0 16px;color:#64748b;font-size:14px;line-height:1.6}" \
    ".tip{background:#fff7ed;color:#9a3412;border:1px solid #fed7aa;border-radius:10px;padding:10px 12px;font-size:13px;line-height:1.5;margin-bottom:14px}" \
    ".warn{background:#fef2f2;color:#b91c1c;border:1px solid #fecaca;border-radius:10px;padding:10px 12px;font-size:13px;line-height:1.5;margin-bottom:14px}" \
    "label{display:block;font-size:14px;font-weight:600;margin:14px 0 6px}" \
    "select,input{width:100%;padding:12px 14px;border:1px solid #cbd5e1;border-radius:10px;font-size:16px;outline:none;background:#fff}" \
    "select:focus,input:focus{border-color:#2563eb;box-shadow:0 0 0 3px rgba(37,99,235,.15)}" \
    "input[readonly]{background:#f1f5f9;color:#475569}" \
    ".hint{color:#64748b;font-size:12px;margin-top:6px;line-height:1.5}" \
    ".scan{display:inline-block;margin-top:8px;font-size:13px;color:#2563eb;text-decoration:none}" \
    "button{width:100%;margin-top:20px;padding:13px;border:0;border-radius:10px;background:#2563eb;color:#fff;font-size:16px;font-weight:600}" \
    "button:active{background:#1d4ed8}" \
    ".msg{display:none;margin-top:12px;padding:10px 12px;border-radius:8px;background:#fef2f2;color:#b91c1c;font-size:13px;line-height:1.5}" \
    ".foot{margin-top:14px;text-align:center;color:#94a3b8;font-size:12px}" \
    "</style></head><body><div class=\"wrap\"><div class=\"card\">" \
    "<h1>连接 Wi-Fi</h1><p class=\"sub\">为 AI 语音机器人配置网络</p>" /* glyph-check: ignore */

#define VOICE_WEB_PAGE_FAIL_BANNER \
    "<div class=\"warn\">连接失败，请重新选择 Wi-Fi 并确认密码。</div>" /* glyph-check: ignore */

#define VOICE_WEB_PAGE_INDEX_FORM \
    "<div class=\"tip\">仅支持 2.4 GHz Wi-Fi，请确认路由器已开启 2.4 GHz 频段。</div>" \
    "<form method=\"post\" action=\"/save\" onsubmit=\"return checkForm()\">" \
    "<label for=\"ssid_select\">选择 Wi-Fi 名称（SSID）</label>" \
    "<select id=\"ssid_select\" name=\"ssid\" onchange=\"onSelect()\">" /* glyph-check: ignore */

#define VOICE_WEB_PAGE_SCAN_PLACEHOLDER_OPTION \
    "<option value=\"\" disabled selected>请选择 Wi-Fi</option>" /* glyph-check: ignore */

#define VOICE_WEB_PAGE_SCAN_MANUAL_OPTION \
    "<option value=\"__manual__\">手动输入其他 Wi-Fi</option>" /* glyph-check: ignore */

#define VOICE_WEB_PAGE_SCAN_EMPTY_OPTION \
    "<option value=\"__manual__\" selected>未扫描到 Wi-Fi，请手动输入</option>" /* glyph-check: ignore */

#define VOICE_WEB_PAGE_INDEX_SUFFIX \
    "</select>" \
    "<div class=\"hint\">请从列表选择附近的 Wi-Fi；隐藏网络请选择“手动输入其他 Wi-Fi”。</div>" \
    "<a class=\"scan\" href=\"/scan\">重新扫描 Wi-Fi</a>" \
    "<label for=\"ssid_manual\">手动输入 Wi-Fi 名称（SSID）</label>" \
    "<input id=\"ssid_manual\" type=\"text\" autocomplete=\"off\" autocapitalize=\"none\" spellcheck=\"false\" maxlength=\"32\" placeholder=\"仅隐藏网络或扫描失败时填写\" disabled>" \
    "<div class=\"hint\">1–32 字节，支持中文名称；手动输入仅用于隐藏网络或扫描失败。</div>" \
    "<label for=\"password\">Wi-Fi 密码</label>" \
    "<input id=\"password\" name=\"password\" type=\"password\" autocomplete=\"off\" maxlength=\"64\" placeholder=\"开放网络请留空\">" \
    "<div class=\"hint\">留空表示开放网络；加密网络请输入 8–64 字节密码。</div>" \
    "<div id=\"msg\" class=\"msg\"></div>" \
    "<button type=\"submit\">保存并连接</button>" \
    "</form></div><div class=\"foot\">保存后设备热点将关闭，并尝试连接路由器</div>" \
    "</div><script>" \
    "function showMsg(t){var m=document.getElementById('msg');m.textContent=t;m.style.display='block';}" \
    "function byteLen(s){if(typeof TextEncoder!=='undefined'){return new TextEncoder().encode(s).length;}return unescape(encodeURIComponent(s)).length;}" \
    "function onSelect(){var s=document.getElementById('ssid_select'),i=document.getElementById('ssid_manual');if(!s||!i)return;if(s.value&&s.value!=='__manual__'){s.name='ssid';i.disabled=true;i.removeAttribute('name');i.value='';}else if(s.value==='__manual__'){s.removeAttribute('name');i.disabled=false;i.name='ssid';i.value='';i.focus();}else{s.name='ssid';i.disabled=true;i.removeAttribute('name');i.value='';}}" \
    "function checkForm(){" \
    "var s=document.getElementById('ssid_select'),m=document.getElementById('ssid_manual');" \
    "var v=(m&&m.name==='ssid')?m.value:(s?s.value:'');" \
    "var p=document.getElementById('password').value;" \
    "var sl=byteLen(v),pl=byteLen(p);" \
    "if(!v||v==='__manual__'||sl<1||sl>32){showMsg('请选择 Wi-Fi，或选择“手动输入其他 Wi-Fi”后填写名称。');return false;}" \
    "if(pl!==0&&(pl<8||pl>64)){showMsg('密码需留空，或为 8–64 字节。');return false;}" \
    "return true;}" \
    "onSelect();" \
    "</script></body></html>" /* glyph-check: ignore */

#define VOICE_WEB_PAGE_SUCCESS_HTML \
    "<!DOCTYPE html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">" \
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">" \
    "<title>已保存</title><style>" \
    "body{margin:0;font-family:-apple-system,BlinkMacSystemFont,\"Segoe UI\",Roboto,\"PingFang SC\",\"Microsoft YaHei\",sans-serif;background:#eef3f8;color:#1f2937}" \
    ".wrap{max-width:420px;margin:0 auto;padding:40px 16px}" \
    ".card{background:#fff;border-radius:16px;padding:24px 20px;box-shadow:0 8px 28px rgba(15,23,42,.08);text-align:center}" \
    "h1{font-size:22px;margin:0 0 12px;color:#15803d}" \
    "p{margin:0;color:#475569;font-size:15px;line-height:1.7}" \
    "</style></head><body><div class=\"wrap\"><div class=\"card\">" \
    "<h1>已保存</h1>" \
    "<p>已保存，设备正在连接 Wi-Fi，可关闭本页</p>" \
    "<p style=\"margin-top:10px;font-size:13px;color:#94a3b8\">如果连接失败，请重新连接设备热点进行配网。</p>" \
    "</div></div></body></html>" /* glyph-check: ignore */

#define VOICE_WEB_PAGE_ERROR_HTML \
    "<!DOCTYPE html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">" \
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">" \
    "<title>保存失败</title><style>" \
    "body{margin:0;font-family:-apple-system,BlinkMacSystemFont,\"Segoe UI\",Roboto,\"PingFang SC\",\"Microsoft YaHei\",sans-serif;background:#eef3f8;color:#1f2937}" \
    ".wrap{max-width:420px;margin:0 auto;padding:40px 16px}" \
    ".card{background:#fff;border-radius:16px;padding:24px 20px;box-shadow:0 8px 28px rgba(15,23,42,.08)}" \
    "h1{font-size:22px;margin:0 0 12px;color:#b91c1c}" \
    "p{margin:0 0 10px;color:#475569;font-size:14px;line-height:1.7}" \
    "a{display:inline-block;margin-top:10px;padding:10px 16px;border-radius:10px;background:#2563eb;color:#fff;text-decoration:none;font-size:14px}" \
    "</style></head><body><div class=\"wrap\"><div class=\"card\">" \
    "<h1>保存失败</h1>" \
    "<p>Wi-Fi 名称需为 1–32 字节，密码需留空或为 8–64 字节，且不能包含控制字符。</p>" \
    "<p>请检查后重新提交，配网热点仍保持开启。</p>" \
    "<a href=\"/\">返回重新填写</a>" \
    "</div></div></body></html>" /* glyph-check: ignore */

#define VOICE_WEB_PAGE_BUSY_HTML \
    "<!DOCTYPE html><html lang=\"zh-CN\"><head><meta charset=\"utf-8\">" \
    "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">" \
    "<title>正在处理</title></head><body style=\"font-family:sans-serif;padding:32px;text-align:center\">" \
    "<h2>已收到配置</h2><p>设备正在处理，请稍候，无需重复提交。</p>" \
    "</body></html>" /* glyph-check: ignore */
