#include "web_handlers.h"
#include "web_html.h"
#include "config.h"
#include "modem.h"
#include "push.h"
#include "wifi_config.h"
#include "esim.h"
extern bool forceLpacDisconnect;
extern String lpacLogBuffer;

extern void enterLpacPassthroughMode(const char* host, uint16_t port);// 进入透传模式，直接连接云端写卡引擎

// 接口：强制断开透传
void handleESimPassthroughStop() {
    if (!checkAuth()) return;
    forceLpacDisconnect = true; // 拨动开关，打破 esim.cpp 里的 while 死循环
    
    lpacLogBuffer += "🛑 收到断开指令 (设备已进入闲置状态)。\n"; // 让前端和控制台都有反馈
    logCaptureLn("正在强制清理残留的 eSIM 逻辑通道...");
    
    // 关键：稍微等 200 毫秒，让 esim.cpp 里的 while 循环有时间识别到 flag 并彻底退出，避免串口抢占
    delay(200); 
    // 盲关 1、2、3 号通道，踢掉被锁死的会话
    for (int i = 1; i <= 3; i++) {
        String cmd = "AT+CCHC=" + String(i);
        sendATCommand(cmd.c_str(), 300); // 盲发指令，每个通道最多等300毫秒
    }
    
    logCaptureLn("✅ 逻辑通道清理完毕，串口控制权已完全归还！");
    server.send(200, "application/json", "{\"success\":true}");
}

// 接口：给网页喂最新的日志
void handleESimPassthroughLogs() {
    if (!checkAuth()) return;
    server.send(200, "text/plain", lpacLogBuffer);
}

// ---- 日志环形缓冲区 ----
String logBuffer[LOG_BUF_SIZE];
int logBufIdx = 0;
int logBufCount = 0;
static String _logLine;  // 行缓冲：logCapture 写入这里，logCaptureLn 提交整行

static void _logAppend(const String& line) {
  logBuffer[logBufIdx] = line;
  logBufIdx = (logBufIdx + 1) % LOG_BUF_SIZE;
  if (logBufCount < LOG_BUF_SIZE) logBufCount++;
}

static void _logCommit() {
  if (_logLine.length() > 0) {
    _logAppend(_logLine);
    _logLine = "";
  }
}

void logCapture(const String& msg) {
  Serial.print(msg);
  _logLine += msg;
}

void logCapture(const char* msg) {
  Serial.print(msg);
  _logLine += msg;
}

void logCaptureF(const char* fmt, ...) {
  char buf[256];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  Serial.print(buf);
  _logLine += buf;
  // 如果格式化字符串以 \n 结尾，则提交此行
  size_t len = strlen(buf);
  if (len > 0 && buf[len - 1] == '\n') {
    _logLine.trim();  // 去掉尾部空格和可能多余的 \n
    _logCommit();
  }
}

void logCaptureLn(const String& msg) {
  Serial.println(msg);
  _logLine += msg;
  _logCommit();
}

void logCaptureLn(const char* msg) {
  Serial.println(msg);
  _logLine += msg;
  _logCommit();
}

// 检查HTTP Basic认证
bool checkAuth() {
  if (!server.authenticate(config.webUser.c_str(), config.webPass.c_str())) {
    server.requestAuthentication(BASIC_AUTH, "SMS Forwarding", "请输入管理员账号密码");
    return false;
  }
  return true;
}

// HTML 属性/文本转义，防止配置值中的引号等破坏页面结构
static String htmlEscape(const String& s) {
  String r;
  r.reserve(s.length() + 8);
  for (unsigned int i = 0; i < s.length(); i++) {
    char c = s.charAt(i);
    switch (c) {
      case '&': r += "&amp;"; break;
      case '"': r += "&quot;"; break;
      case '<': r += "&lt;"; break;
      case '>': r += "&gt;"; break;
      default: r += c;
    }
  }
  return r;
}

static String pushTypeOption(int value, const char* label, PushType current) {
  return "<option value=\"" + String(value) + "\"" +
         (current == (PushType)value ? " selected" : "") + ">" + label + "</option>";
}

static void appendPushTypeOptions(String& html, PushType current) {
  html += pushTypeOption(PUSH_TYPE_POST_JSON, "POST JSON（通用格式）", current);
  html += pushTypeOption(PUSH_TYPE_BARK, "Bark（iOS推送）", current);
  html += pushTypeOption(PUSH_TYPE_GET, "GET 请求", current);
  html += pushTypeOption(PUSH_TYPE_DINGTALK, "钉钉机器人", current);
  html += pushTypeOption(PUSH_TYPE_PUSHPLUS, "PushPlus", current);
  html += pushTypeOption(PUSH_TYPE_SERVERCHAN, "Server酱", current);
  html += pushTypeOption(PUSH_TYPE_CUSTOM, "自定义模板（POST）", current);
  html += pushTypeOption(PUSH_TYPE_FEISHU, "飞书机器人", current);
  html += pushTypeOption(PUSH_TYPE_GOTIFY, "Gotify", current);
  html += pushTypeOption(PUSH_TYPE_TELEGRAM, "Telegram Bot", current);
}

static bool isValidPushType(int typeVal) {
  return typeVal >= PUSH_TYPE_POST_JSON && typeVal <= PUSH_TYPE_TELEGRAM;
}
// 处理 eSIM 透传模式请求

void handleESimPassthrough() {
    if (!checkAuth()) return;
    
    String host = server.arg("host");
    int port = server.arg("port").toInt();

    if (host.length() == 0 || port == 0) {
        server.send(400, "application/json", "{\"success\":false,\"message\":\"IP或端口无效\"}");
        return;
    }

    // 💡 骚操作：在进入死循环透传前，先给浏览器回复 HTTP 200，防止浏览器一直转圈报错
    server.send(200, "application/json", "{\"success\":true,\"message\":\"指令已下达，系统进入透传模式，请查看控制台日志！\"}");
    
    // 稍微等 100ms，让 HTTP 报文飞出 ESP32 的网卡
    delay(100);

    // 正式进入透传死循环 (此时网页会挂起，直到透传结束)
    enterLpacPassthroughMode(host.c_str(), port);
}

// 处理配置页面请求 (终极分块传输版，彻底解决内存碎片)
void handleRoot() {
  if (!checkAuth()) return;
  
  // 1. 提取动态获取 WiFi 选项的逻辑
  String wifiOptions = "";
  if (WiFi.status() == WL_CONNECTED && WiFi.getMode() == WIFI_STA) {
    String currentSsid = WiFi.SSID();
    wifiOptions += "<option value=\"" + htmlEscape(currentSsid) + "\" selected>";
    wifiOptions += htmlEscape(currentSsid) + " (已连接 - 信号: " + String(WiFi.RSSI()) + " dBm)</option>";
    wifiOptions += "<option value=\"\">[提示：若需重新配网，请将设备带离当前无线区域或断开路由器]</option>";
  } else {
    int n = WiFi.scanNetworks();
    if (n == 0) {
      wifiOptions += "<option value=''>未扫描到任何无线网络</option>";
    } else {
      for (int i = 0; i < n; ++i) {
        String scannedSsid = WiFi.SSID(i);
        int32_t rssi = WiFi.RSSI(i);
        String selected = (scannedSsid == WiFi.SSID()) ? " selected" : "";
        wifiOptions += "<option value=\"" + htmlEscape(scannedSsid) + "\"" + selected + ">";
        wifiOptions += htmlEscape(scannedSsid) + " (" + String(rssi) + " dBm)</option>";
      }
    }
    WiFi.scanDelete();
  }

  // 2. 准备概览页面的状态数据
  bool emailOk = config.smtpServer.length() > 0 && config.smtpUser.length() > 0 &&
                 config.smtpPass.length() > 0 && config.smtpSendTo.length() > 0;
  int pushCount = 0;
  for (int i = 0; i < MAX_PUSH_CHANNELS; i++) {
    if (config.pushChannels[i].enabled) pushCount++;
  }
  long uptimeSec = millis() / 1000;
  char uptimeBuf[16];
  snprintf(uptimeBuf, sizeof(uptimeBuf), "%ld:%02ld:%02ld", uptimeSec / 3600, (uptimeSec % 3600) / 60, uptimeSec % 60);

  // ==========================================
  // 【核心黑科技：流式分块传输】
  // ==========================================
  
  // 找到占位符在原始常量字符串中的物理位置
  const char* pushMarker = "%PUSH_CHANNELS%";
  const char* markerPtr = strstr(htmlPage, pushMarker);

  if (!markerPtr) {
      server.send(500, "text/plain", "HTML Template Error: PUSH_CHANNELS marker not found.");
      return;
  }

  // 告诉浏览器：我们要分块发数据了，不要等 Content-Length
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/html", "");

  // --- 第一部分：复制并发送占位符【之前】的 HTML ---
  size_t part1Len = markerPtr - htmlPage;
  String htmlPart1;
  htmlPart1.reserve(part1Len + 2048); // 安全包场，防止溢出
  for(size_t i = 0; i < part1Len; i++) {
      htmlPart1 += htmlPage[i];
  }

  // 执行上半部分的变量替换
  htmlPart1.replace("%IP%", WiFi.localIP().toString());
  htmlPart1.replace("%WIFI_SSID%", String(WiFi.SSID()));
  htmlPart1.replace("%FREE_HEAP%", String(ESP.getFreeHeap() / 1024) + " KB");
  htmlPart1.replace("%UPTIME%", String(uptimeBuf));
  // 读取温度并替换占位符
  float current_temp = temperatureRead();
  htmlPart1.replace("%MANUAL_PHONE%", config.manualPhone); // 【新增】将内存中的备用号码填入输入框
  htmlPart1.replace("%DEVICE_NAME%", htmlEscape(config.deviceName)); // 【新增】将内存中的设备名称填入输入框
  htmlPart1.replace("%ESP_TEMP%", String(current_temp, 1) + " &deg;C");
  htmlPart1.replace("%WEB_USER%", config.webUser);
  htmlPart1.replace("%WEB_PASS%", config.webPass);
  htmlPart1.replace("%SMTP_SERVER%", config.smtpServer);
  htmlPart1.replace("%SMTP_PORT%", String(config.smtpPort));
  htmlPart1.replace("%SMTP_USER%", config.smtpUser);
  htmlPart1.replace("%SMTP_PASS%", config.smtpPass);
  htmlPart1.replace("%SMTP_SEND_TO%", config.smtpSendTo);
  htmlPart1.replace("%WIFI_SELECT_OPTIONS%", wifiOptions);
  htmlPart1.replace("%WIFI_PASS_VAL%", String(WIFI_PASS));
  htmlPart1.replace("%SMTP_CHECK%", emailOk ? "已配置" : "未配置");
  htmlPart1.replace("%MODEM_CHECK%", modemReady ? "已就绪" : "未就绪");
  htmlPart1.replace("%PUSH_COUNT%", String(pushCount));
  htmlPart1.replace("%MAX_PUSH_CHANNELS%", String(MAX_PUSH_CHANNELS));
  htmlPart1.replace("%ADMIN_PHONE%", config.adminPhone); 
  
  server.sendContent(htmlPart1); // 发送上半部分到网络
  htmlPart1 = ""; // 立刻释放内存！极其关键！

  // --- 第二部分：边生成边发送推送通道 (不占用堆内存) ---
  for (int i = 0; i < MAX_PUSH_CHANNELS; i++) {
      String chHtml = "";
      chHtml.reserve(2048);
      const PushChannel& ch = config.pushChannels[i];
      String idx = String(i);
      String enabledClass = ch.enabled ? " enabled" : "";
      String checked = ch.enabled ? " checked" : "";
      
      chHtml += "<div class=\"push-channel" + enabledClass + "\" id=\"channel" + idx + "\">";
      chHtml += "<div class=\"push-channel-header\">";
      chHtml += "<input type=\"checkbox\" name=\"push" + idx + "en\" id=\"push" + idx + "en\" onchange=\"toggleChannel(" + idx + ")\"" + checked + ">";
      chHtml += "<label for=\"push" + idx + "en\" class=\"label-inline\">启用推送通道 " + String(i + 1) + "</label>";
      chHtml += "</div>";
      chHtml += "<div class=\"push-channel-body\">";
      
      chHtml += "<div class=\"form-group\"><label>通道名称</label>";
      chHtml += "<input type=\"text\" name=\"push" + idx + "name\" value=\"" + htmlEscape(ch.name) + "\" placeholder=\"自定义名称\"></div>";
      
      chHtml += "<div class=\"form-group\"><label>推送方式</label>";
      chHtml += "<select name=\"push" + idx + "type\" id=\"push" + idx + "type\" onchange=\"updateTypeHint(" + idx + ")\">";
      appendPushTypeOptions(chHtml, ch.type);
      chHtml += "</select><div class=\"push-type-hint\" id=\"hint" + idx + "\"></div></div>";
      
      chHtml += "<div class=\"form-group\"><label>推送URL/Webhook</label>";
      chHtml += "<input type=\"text\" name=\"push" + idx + "url\" value=\"" + htmlEscape(ch.url) + "\" placeholder=\"http://your-server.com/api 或 webhook地址\"></div>";
      
      chHtml += "<div id=\"extra" + idx + "\" style=\"display:none;\"><div class=\"form-group\">";
      chHtml += "<label id=\"key1label" + idx + "\">参数1</label><input type=\"text\" name=\"push" + idx + "key1\" id=\"key1" + idx + "\" value=\"" + htmlEscape(ch.key1) + "\"></div>";
      chHtml += "<div class=\"form-group\" id=\"key2group" + idx + "\"><label id=\"key2label" + idx + "\">参数2</label>";
      chHtml += "<input type=\"text\" name=\"push" + idx + "key2\" id=\"key2" + idx + "\" value=\"" + htmlEscape(ch.key2) + "\"></div></div>";
      
      chHtml += "<div id=\"custom" + idx + "\" style=\"display:none;\"><div class=\"form-group\">";
      chHtml += "<label>请求体模板（使用 {sender} {message} {timestamp} 占位符）</label>";
      chHtml += "<textarea name=\"push" + idx + "body\" rows=\"4\" style=\"width:100%;font-family:monospace;\">" + htmlEscape(ch.customBody) + "</textarea></div></div>";
      
      chHtml += "</div></div>";
      
      server.sendContent(chHtml); // 单个通道拼完就立刻发给浏览器！
  }

  // --- 第三部分：复制并发送占位符【之后】的 HTML ---
  String htmlPart2 = String(markerPtr + strlen(pushMarker));
  htmlPart2.replace("%ADMIN_PHONE%", config.adminPhone);

  htmlPart2.replace("%NUMBER_BLACK_LIST%", config.numberBlackList);
  htmlPart2.replace("%MAX_PUSH_CHANNELS%", String(MAX_PUSH_CHANNELS));
  htmlPart2.replace("%AUTO_SMS_ENABLED_CHECKED%", config.autoSms.enabled ? "checked" : "");
  htmlPart2.replace("%AUTO_SMS_TARGET_NUMBER%", String(config.autoSms.targetNumber));
  htmlPart2.replace("%AUTO_SMS_MESSAGE%", String(config.autoSms.message));
  htmlPart2.replace("%AUTO_SMS_INTERVAL_DAYS%", String(config.autoSms.intervalDays));
  
  // 将 Unix 时间戳转换为 YYYY-MM-DD 格式展示给前端
  String lastDateStr = "";
  if (config.autoSms.lastSentTime > 0) {
      struct tm *ptm = localtime((time_t*)&config.autoSms.lastSentTime);
      char buf[16];
      // 格式化为 YYYY-MM-DD
      snprintf(buf, sizeof(buf), "%04d-%02d-%02d", ptm->tm_year + 1900, ptm->tm_mon + 1, ptm->tm_mday);
      lastDateStr = String(buf);
  }
  htmlPart2.replace("%AUTO_SMS_LAST_SENT_DATE%", lastDateStr);
  
  htmlPart2.replace("%PROXY_MODE_0%", config.esimProxyMode == 0 ? "selected" : "");
  htmlPart2.replace("%PROXY_MODE_1%", config.esimProxyMode == 1 ? "selected" : "");
  htmlPart2.replace("%PROXY_MODE_2%", config.esimProxyMode == 2 ? "selected" : "");
  htmlPart2.replace("%ESIM_PROXY_URL%", config.esimProxyUrl);
  htmlPart2.replace("%ESIM_LPAC_TARGET%", config.esimLpacTarget);
  server.sendContent(htmlPart2);
  // 发送结束标志，通知浏览器页面加载完毕
  server.sendContent("");
}

// 处理工具箱页面请求 — 已整合到主页，直接返回主页
void handleToolsPage() {
  handleRoot();
}

// 处理飞行模式控制请求
void handleFlightMode() {
  if (!checkAuth()) return;
  
  String action = server.arg("action");
  String json = "{";
  bool success = false;
  String message = "";
  
  if (action == "query") {
    // 查询当前功能模式
    logCaptureLn(String("网页端查询飞行模式: AT+CFUN?"));
    String resp = sendATCommand("AT+CFUN?", 2000);
    logCaptureLn(String("CFUN查询响应: " + resp));
    
    if (resp.indexOf("+CFUN:") >= 0) {
      success = true;
      int idx = resp.indexOf("+CFUN:");
      int mode = resp.substring(idx + 6).toInt();
      
      String modeStr;
      String statusIcon;
      if (mode == 0) {
        modeStr = "最小功能模式（关机）";
        statusIcon = "🔴";
      } else if (mode == 1) {
        modeStr = "全功能模式（正常）";
        statusIcon = "🟢";
      } else if (mode == 4) {
        modeStr = "飞行模式（射频关闭）";
        statusIcon = "✈️";
      } else {
        modeStr = "未知模式 (" + String(mode) + ")";
        statusIcon = "❓";
      }
      
      message = "<table class='info-table'>";
      message += "<tr><td>当前状态</td><td>" + statusIcon + " " + modeStr + "</td></tr>";
      message += "<tr><td>CFUN值</td><td>" + String(mode) + "</td></tr>";
      message += "</table>";
    } else {
      message = "查询失败";
    }
  }
  else if (action == "toggle") {
    // 先查询当前状态
    String resp = sendATCommand("AT+CFUN?", 2000);
    logCaptureLn(String("CFUN查询响应: " + resp));
    
    if (resp.indexOf("+CFUN:") >= 0) {
      int idx = resp.indexOf("+CFUN:");
      int currentMode = resp.substring(idx + 6).toInt();
      
      // 切换模式：1(正常) <-> 4(飞行模式)
      int newMode = (currentMode == 1) ? 4 : 1;
      String cmd = "AT+CFUN=" + String(newMode);
      
      logCaptureLn(String("切换飞行模式: " + cmd));
      String setResp = sendATCommand(cmd.c_str(), 5000);
      logCaptureLn(String("CFUN设置响应: " + setResp));
      
      if (setResp.indexOf("OK") >= 0) {
        success = true;
        if (newMode == 4) {
          message = "已开启飞行模式 ✈️<br>模组射频已关闭，无法收发短信";
        } else {
          message = "已关闭飞行模式 🟢<br>模组恢复正常工作";
        }
      } else {
        message = "切换失败: " + setResp;
      }
    } else {
      message = "无法获取当前状态";
    }
  }
  else if (action == "on") {
    // 强制开启飞行模式
    logCaptureLn(String("网页端强制开启飞行模式: AT+CFUN=4"));
    String resp = sendATCommand("AT+CFUN=4", 5000);
    if (resp.indexOf("OK") >= 0) {
      success = true;
      message = "已开启飞行模式 ✈️";
    } else {
      message = "开启失败: " + resp;
    }
  }
  else if (action == "off") {
    // 强制关闭飞行模式
    logCaptureLn(String("网页端关闭飞行模式: AT+CFUN=1"));
    String resp = sendATCommand("AT+CFUN=1", 5000);
    if (resp.indexOf("OK") >= 0) {
      success = true;
      message = "已关闭飞行模式 🟢";
    } else {
      message = "关闭失败: " + resp;
    }
  }
  else {
    message = "未知操作";
  }
  
  json += "\"success\":" + String(success ? "true" : "false") + ",";
  json += "\"message\":\"" + message + "\"";
  json += "}";
  
  server.send(200, "application/json", json);
}

// 处理AT指令测试请求
void handleATCommand() {
  if (!checkAuth()) return;
  
  String cmd = server.arg("cmd");
  bool success = false;
  String message = "";
  
  if (cmd.length() == 0) {
    message = "错误：指令不能为空";
  } else {
    logCaptureLn(String("网页端发送AT指令: " + cmd));
    String resp = sendATCommand(cmd.c_str(), 5000);
    logCaptureLn(String("模组响应: " + resp));
    
    if (resp.length() > 0) {
      success = true;
      message = resp;
    } else {
      message = "超时或无响应";
    }
  }
  
  String json = "{";
  json += "\"success\":" + String(success ? "true" : "false") + ",";
  json += "\"message\":\"" + jsonEscape(message) + "\"";
  json += "}";
  
  server.send(200, "application/json", json);
}

// 处理模组信息查询请求
void handleQuery() {
  if (!checkAuth()) return;
  
  String type = server.arg("type");
  String json = "{";
  bool success = false;
  String message = "";
  
  if (type == "ati") {
    // 固件信息查询
    String resp = sendATCommand("ATI", 2000);
    logCaptureLn(String("ATI响应: " + resp));
    
    if (resp.indexOf("OK") >= 0) {
      success = true;
      // 解析ATI响应
      String manufacturer = "未知";
      String model = "未知";
      String version = "未知";
      
      // 按行解析
      int lineStart = 0;
      int lineNum = 0;
      for (int i = 0; i < resp.length(); i++) {
        if (resp.charAt(i) == '\n' || i == resp.length() - 1) {
          String line = resp.substring(lineStart, i);
          line.trim();
          if (line.length() > 0 && line != "ATI" && line != "OK") {
            lineNum++;
            if (lineNum == 1) manufacturer = line;
            else if (lineNum == 2) model = line;
            else if (lineNum == 3) version = line;
          }
          lineStart = i + 1;
        }
      }
      
      message = "<table class='info-table'>";
      message += "<tr><td>制造商</td><td>" + manufacturer + "</td></tr>";
      message += "<tr><td>模组型号</td><td>" + model + "</td></tr>";
      message += "<tr><td>固件版本</td><td>" + version + "</td></tr>";
      message += "</table>";
    } else {
      message = "查询失败";
    }
  }
  else if (type == "signal") {
    // 信号质量查询
    String resp = sendATCommand("AT+CESQ", 2000);
    logCaptureLn(String("CESQ响应: " + resp));
    
    if (resp.indexOf("+CESQ:") >= 0) {
      success = true;
      // 解析 +CESQ: <rxlev>,<ber>,<rscp>,<ecno>,<rsrq>,<rsrp>
      int idx = resp.indexOf("+CESQ:");
      String params = resp.substring(idx + 6);
      int endIdx = params.indexOf('\r');
      if (endIdx < 0) endIdx = params.indexOf('\n');
      if (endIdx > 0) params = params.substring(0, endIdx);
      params.trim();
      
      // 分割参数
      String values[6];
      int valIdx = 0;
      int startPos = 0;
      for (int i = 0; i <= params.length() && valIdx < 6; i++) {
        if (i == params.length() || params.charAt(i) == ',') {
          values[valIdx] = params.substring(startPos, i);
          values[valIdx].trim();
          valIdx++;
          startPos = i + 1;
        }
      }
      
      // RSRP转换为dBm (0-97映射到-140到-44 dBm, 99表示未知)
      int rsrp = values[5].toInt();
      String rsrpStr;
      if (rsrp == 99 || rsrp == 255) {
        rsrpStr = "未知";
      } else {
        int rsrpDbm = -140 + rsrp;
        rsrpStr = String(rsrpDbm) + " dBm";
        if (rsrpDbm >= -80) rsrpStr += " (信号极好)";
        else if (rsrpDbm >= -90) rsrpStr += " (信号良好)";
        else if (rsrpDbm >= -100) rsrpStr += " (信号一般)";
        else if (rsrpDbm >= -110) rsrpStr += " (信号较弱)";
        else rsrpStr += " (信号很差)";
      }
      
      // RSRQ转换 (0-34映射到-19.5到-3 dB)
      int rsrq = values[4].toInt();
      String rsrqStr;
      if (rsrq == 99 || rsrq == 255) {
        rsrqStr = "未知";
      } else {
        float rsrqDb = -19.5 + rsrq * 0.5;
        rsrqStr = String(rsrqDb, 1) + " dB";
      }
      
      message = "<table class='info-table'>";
      message += "<tr><td>信号强度 (RSRP)</td><td>" + rsrpStr + "</td></tr>";
      message += "<tr><td>信号质量 (RSRQ)</td><td>" + rsrqStr + "</td></tr>";
      message += "<tr><td>原始数据</td><td>" + params + "</td></tr>";
      message += "</table>";
    } else {
      message = "查询失败";
    }
  }
  else if (type == "siminfo") {
    // SIM卡信息查询
    success = true;
    message = "<table class='info-table'>";
    
    // 查询IMSI
    String resp = sendATCommand("AT+CIMI", 2000);
    String imsi = "未知";
    if (resp.indexOf("OK") >= 0) {
      int start = resp.indexOf('\n');
      if (start >= 0) {
        int end = resp.indexOf('\n', start + 1);
        if (end < 0) end = resp.indexOf('\r', start + 1);
        if (end > start) {
          imsi = resp.substring(start + 1, end);
          imsi.trim();
          if (imsi == "OK" || imsi.length() < 10) imsi = "未知";
        }
      }
    }
    message += "<tr><td>IMSI</td><td>" + imsi + "</td></tr>";
    
    // 查询ICCID
    resp = sendATCommand("AT+ICCID", 2000);
    String iccid = "未知";
    if (resp.indexOf("+ICCID:") >= 0) {
      int idx = resp.indexOf("+ICCID:");
      String tmp = resp.substring(idx + 7);
      int endIdx = tmp.indexOf('\r');
      if (endIdx < 0) endIdx = tmp.indexOf('\n');
      if (endIdx > 0) iccid = tmp.substring(0, endIdx);
      iccid.trim();
    }
    message += "<tr><td>ICCID</td><td>" + iccid + "</td></tr>";
    
// ============ 查询本机号码 (实时探测 + 缓存兜底) ============
    String cnumResp = sendATCommand("AT+CNUM", 1500);
    String liveNum = "";
    
    // 尝试解析 AT+CNUM 的返回结果
    int firstQuote = cnumResp.indexOf("\",\"");
    if (firstQuote != -1) {
      int secondQuote = cnumResp.indexOf("\"", firstQuote + 3);
      if (secondQuote != -1) {
        liveNum = cnumResp.substring(firstQuote + 3, secondQuote);
      }
    }
    liveNum.replace("NonNull", "");
    liveNum.trim();

    // 核心逻辑：如果本次从底层芯片真实读到了号码，就强制更新全局缓存！
    if (liveNum.length() > 0) {
        localPhoneNumber = liveNum;
        logCaptureLn("已从底层模组读取并更新本机号码: " + localPhoneNumber);
    } 

    // 决定最终显示的内容（如果刚才没读到，就会自然沿用缓存里的号码）
    String phoneNum = localPhoneNumber;
    if (phoneNum.length() == 0 || phoneNum == "未知号码") {
        phoneNum = "未存储或不支持 (海外漫游卡常见)";
    }
    
    message += "<tr><td>本机号码</td><td>" + phoneNum + "</td></tr>";
    
    message += "</table>";
  }
  else if (type == "network") {
    // 网络状态查询
    success = true;
    message = "<table class='info-table'>";
    
    // 查询网络注册状态
    String resp = sendATCommand("AT+CEREG?", 2000);
    String regStatus = "未知";
    if (resp.indexOf("+CEREG:") >= 0) {
      int idx = resp.indexOf("+CEREG:");
      String tmp = resp.substring(idx + 7);
      int commaIdx = tmp.indexOf(',');
      if (commaIdx >= 0) {
        String stat = tmp.substring(commaIdx + 1, commaIdx + 2);
        int s = stat.toInt();
        switch(s) {
          case 0: regStatus = "未注册，未搜索"; break;
          case 1: regStatus = "已注册，本地网络"; break;
          case 2: regStatus = "未注册，正在搜索"; break;
          case 3: regStatus = "注册被拒绝"; break;
          case 4: regStatus = "未知"; break;
          case 5: regStatus = "已注册，漫游"; break;
          default: regStatus = "状态码: " + stat;
        }
      }
    }
    message += "<tr><td>网络注册</td><td>" + regStatus + "</td></tr>";
    
    // 查询运营商
    resp = sendATCommand("AT+COPS?", 2000);
    String oper = "未知";
    if (resp.indexOf("+COPS:") >= 0) {
      int idx = resp.indexOf(",\"");
      if (idx >= 0) {
        int endIdx = resp.indexOf("\"", idx + 2);
        if (endIdx > idx) {
          oper = resp.substring(idx + 2, endIdx);
        }
      }
    }
    message += "<tr><td>运营商</td><td>" + oper + "</td></tr>";
    
    // 查询PDP上下文激活状态
    resp = sendATCommand("AT+CGACT?", 2000);
    String pdpStatus = "未激活";
    if (resp.indexOf("+CGACT: 1,1") >= 0) {
      pdpStatus = "已激活";
    } else if (resp.indexOf("+CGACT:") >= 0) {
      pdpStatus = "未激活";
    }
    message += "<tr><td>数据连接</td><td>" + pdpStatus + "</td></tr>";
    
    // 查询APN
    resp = sendATCommand("AT+CGDCONT?", 2000);
    String apn = "未知";
    if (resp.indexOf("+CGDCONT:") >= 0) {
      int idx = resp.indexOf(",\"");
      if (idx >= 0) {
        idx = resp.indexOf(",\"", idx + 2);  // 跳过PDP类型
        if (idx >= 0) {
          int endIdx = resp.indexOf("\"", idx + 2);
          if (endIdx > idx) {
            apn = resp.substring(idx + 2, endIdx);
            if (apn.length() == 0) apn = "(自动)";
          }
        }
      }
    }
    message += "<tr><td>APN</td><td>" + apn + "</td></tr>";
    
    message += "</table>";
  }
  else if (type == "wifi") {
    // WiFi状态查询
    success = true;
    message = "<table class='info-table'>";
    
    // WiFi连接状态
    String wifiStatus = WiFi.isConnected() ? "已连接" : "未连接";
    message += "<tr><td>连接状态</td><td>" + wifiStatus + "</td></tr>";
    
    // SSID
    String ssid = WiFi.SSID();
    if (ssid.length() == 0) ssid = "未知";
    message += "<tr><td>当前SSID</td><td>" + ssid + "</td></tr>";
    
    // 信号强度 RSSI
    int rssi = WiFi.RSSI();
    String rssiStr = String(rssi) + " dBm";
    if (rssi >= -50) rssiStr += " (信号极好)";
    else if (rssi >= -60) rssiStr += " (信号很好)";
    else if (rssi >= -70) rssiStr += " (信号良好)";
    else if (rssi >= -80) rssiStr += " (信号一般)";
    else if (rssi >= -90) rssiStr += " (信号较弱)";
    else rssiStr += " (信号很差)";
    message += "<tr><td>信号强度 (RSSI)</td><td>" + rssiStr + "</td></tr>";
    
    // IP地址
    message += "<tr><td>IP地址</td><td>" + WiFi.localIP().toString() + "</td></tr>";
    
    // 网关
    message += "<tr><td>网关</td><td>" + WiFi.gatewayIP().toString() + "</td></tr>";
    
    // 子网掩码
    message += "<tr><td>子网掩码</td><td>" + WiFi.subnetMask().toString() + "</td></tr>";
    
    // DNS
    message += "<tr><td>DNS服务器</td><td>" + WiFi.dnsIP().toString() + "</td></tr>";
    
    // MAC地址
    message += "<tr><td>MAC地址</td><td>" + WiFi.macAddress() + "</td></tr>";
    
    // BSSID (路由器MAC)
    message += "<tr><td>路由器BSSID</td><td>" + WiFi.BSSIDstr() + "</td></tr>";
    
    // 信道
    message += "<tr><td>WiFi信道</td><td>" + String(WiFi.channel()) + "</td></tr>";
    
    message += "</table>";
  }
  else {
    message = "未知的查询类型";
  }
  
  json += "\"success\":" + String(success ? "true" : "false") + ",";
  json += "\"message\":\"" + message + "\"";
  json += "}";
  
  server.send(200, "application/json", json);
}

// 处理发送短信请求
void handleSendSms() {
  if (!checkAuth()) return;
  
  String phone = server.arg("phone");
  String content = server.arg("content");
  
  phone.trim();
  content.trim();
  
  if (phone.length() == 0 || content.length() == 0) {
    // 处理空输入，直接返回完整错误页面
    String errHtml = "<!DOCTYPE html><html><head><meta charset=\"UTF-8\"><meta http-equiv=\"refresh\" content=\"3;url=/sms\"><title>错误</title><style>body{font-family:Arial,sans-serif;text-align:center;padding-top:100px;background:#f5f5f5;} .error{padding:20px;border-radius:10px;display:inline-block;background:#f44336;color:white;}</style></head><body><div class=\"error\"><h2>❌ 错误：号码或内容不能为空</h2><p>3秒后返回...</p></div></body></html>";
    server.send(200, "text/html", errHtml);
    return;
  }

  logCaptureLn(String("网页端发送短信请求"));
  logCaptureLn(String("目标号码: " + phone));
  logCaptureLn(String("短信内容: " + content));

  // 1. 分段发送内容（未知长度）
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/html", "");

  // 2. 立刻发送“上半部分”网页（黄色的等待界面）
  String htmlStart = R"rawliteral(
  <!DOCTYPE html>
  <html>
  <head>
    <meta charset="UTF-8">
    <title>发送中...</title>
    <style>
      body { font-family: Arial, sans-serif; text-align: center; padding-top: 100px; background: #f5f5f5; transition: background 0.5s; }
      #status-box { padding: 20px; border-radius: 10px; display: inline-block; background: #FF9800; color: white; box-shadow: 0 4px 8px rgba(0,0,0,0.1); }
    </style>
  </head>
  <body>
    <div id="status-box">
      <h2 id="status-icon">⏳ 正在发送中...</h2>
      <p id="status-msg">如使用海外漫游卡，发送可能需要 30-40 秒。请自行返回</p>
    </div>
  )rawliteral";
  server.sendContent(htmlStart); 

  // 3. 开始执行耗时的发短信操作
  bool success = sendSMS(phone.c_str(), content.c_str());
  String resultMsg = success ? "短信发送成功！" : "短信发送失败，请检查模组状态";
  String bgColor = success ? "#4CAF50" : "#f44336"; // 成功变绿，失败变红
  String icon = success ? "✅" : "❌";

  // 4. 短信发完了，发送“下半部分”网页（用 JS 动态修改页面内容）
  String htmlEnd = String(R"rawliteral(
    <script>
      // 短信发送完毕，修改网页内容为最终结果
      var box = document.getElementById('status-box');
      box.style.background = ')rawliteral") + bgColor + R"rawliteral(';
      document.getElementById('status-icon').innerHTML = ')rawliteral" + icon + " " + resultMsg + R"rawliteral(';
      document.getElementById('status-msg').innerHTML = '3秒后自动返回发送页面...';
      
      // 3秒后跳转回主页
      setTimeout(function() { window.location.href = '/sms'; }, 3000);
    </script>
  </body>
  </html>
  )rawliteral";
  
  server.sendContent(htmlEnd); // 发送收尾的 HTML
  server.sendContent("");      // 发送一个空字符串，告诉浏览器分段传输结束
}

// 处理Ping请求
void handlePing() {
  if (!checkAuth()) return;
  
  logCaptureLn(String("网页端发起Ping请求"));
  
  // 清空串口缓冲区
  while (Serial1.available()) Serial1.read();
  
  // 激活PDP上下文（数据连接）
  logCaptureLn(String("激活数据连接(CGACT)..."));
  String activateResp = sendATCommand("AT+CGACT=1,1", 10000);
  logCaptureLn(String("CGACT响应: " + activateResp));
  
  // 检查激活是否成功（OK或已激活的情况）
  bool networkActivated = (activateResp.indexOf("OK") >= 0);
  if (!networkActivated) {
    logCaptureLn(String("数据连接激活失败，尝试继续执行..."));
  }
  
  // 清空串口缓冲区
  while (Serial1.available()) Serial1.read();
  delay(500);  // 等待网络稳定
  
  // 发送MPING命令，ping 8.8.8.8，超时30秒，ping 1次
  Serial1.println("AT+MPING=\"8.8.8.8\",30,1");
  
  // 等待响应
  unsigned long start = millis();
  String resp = "";
  bool gotOK = false;
  bool gotError = false;
  bool gotPingResult = false;
  String pingResultMsg = "";
  
  // 等待最多35秒（30秒超时 + 5秒余量）
  while (millis() - start < 35000) {
    while (Serial1.available()) {
      char c = Serial1.read();
      resp += c;
      logCapture(String(c));  // 调试输出
      
      // 检查是否收到OK
      if (resp.indexOf("OK") >= 0 && !gotOK) {
        gotOK = true;
      }
      
      // 检查是否收到ERROR
      if (resp.indexOf("+CME ERROR") >= 0 || resp.indexOf("ERROR") >= 0) {
        gotError = true;
        pingResultMsg = "模组返回错误";
        break;
      }
      
      // 检查是否收到Ping结果URC
      // 成功格式: +MPING: 1,8.8.8.8,32,xxx,xxx
      // 失败格式: +MPING: 2 或其他
      int mpingIdx = resp.indexOf("+MPING:");
      if (mpingIdx >= 0) {
        // 找到换行符确定完整的一行
        int lineEnd = resp.indexOf('\n', mpingIdx);
        if (lineEnd >= 0) {
          String mpingLine = resp.substring(mpingIdx, lineEnd);
          mpingLine.trim();
          logCaptureLn(String("收到MPING结果: " + mpingLine));
          
          // 解析结果
          // +MPING: <result>[,<ip>,<packet_len>,<time>,<ttl>]
          int colonIdx = mpingLine.indexOf(':');
          if (colonIdx >= 0) {
            String params = mpingLine.substring(colonIdx + 1);
            params.trim();
            
            // 获取第一个参数（result）
            int commaIdx = params.indexOf(',');
            String resultStr;
            if (commaIdx >= 0) {
              resultStr = params.substring(0, commaIdx);
            } else {
              resultStr = params;
            }
            resultStr.trim();
            int result = resultStr.toInt();
            
            gotPingResult = true;
            
            // result=0或1都表示成功（不同模组可能返回不同值）
            // 如果有完整的响应参数（IP、时间等），也视为成功
            bool pingSuccess = (result == 0 || result == 1) || (params.indexOf(',') >= 0 && params.length() > 5);
            
            if (pingSuccess) {
              // 成功，解析详细信息
              // 格式: 0/1,"8.8.8.8",16,时间,TTL
              int idx1 = params.indexOf(',');
              if (idx1 >= 0) {
                String rest = params.substring(idx1 + 1);
                // 处理IP地址（可能带引号）
                String ip;
                int idx2;
                if (rest.startsWith("\"")) {
                  // 带引号的IP
                  int quoteEnd = rest.indexOf('\"', 1);
                  if (quoteEnd >= 0) {
                    ip = rest.substring(1, quoteEnd);
                    idx2 = rest.indexOf(',', quoteEnd);
                  } else {
                    idx2 = rest.indexOf(',');
                    ip = rest.substring(0, idx2);
                  }
                } else {
                  idx2 = rest.indexOf(',');
                  ip = rest.substring(0, idx2);
                }
                
                if (idx2 >= 0) {
                  rest = rest.substring(idx2 + 1);
                  int idx3 = rest.indexOf(',');  // packet_len后
                  if (idx3 >= 0) {
                    rest = rest.substring(idx3 + 1);
                    int idx4 = rest.indexOf(',');  // time后
                    String timeStr, ttlStr;
                    if (idx4 >= 0) {
                      timeStr = rest.substring(0, idx4);
                      ttlStr = rest.substring(idx4 + 1);
                    } else {
                      timeStr = rest;
                      ttlStr = "N/A";
                    }
                    timeStr.trim();
                    ttlStr.trim();
                    pingResultMsg = "目标: " + ip + ", 延迟: " + timeStr + "ms, TTL: " + ttlStr;
                  }
                }
              }
              if (pingResultMsg.length() == 0) {
                pingResultMsg = "Ping成功";
              }
            } else {
              // 失败
              pingResultMsg = "Ping超时或目标不可达 (错误码: " + String(result) + ")";
            }
            break;
          }
        }
      }
    }
    
    if (gotError || gotPingResult) break;
    server.handleClient();
  }
  
  logCaptureLn(String("\nPing操作完成"));
  
  // 关闭数据连接以节省流量
  logCaptureLn(String("关闭PDP上下文(CGACT=0)..."));
  String deactivateResp = sendATCommand("AT+CGACT=0,1", 5000);
  logCaptureLn(String("CGACT关闭响应: " + deactivateResp));
  
  // 构建JSON响应
  String json = "{";
  if (gotPingResult && pingResultMsg.indexOf("延迟") >= 0) {
    json += "\"success\":true,";
    json += "\"message\":\"" + pingResultMsg + "\"";
  } else if (gotError) {
    json += "\"success\":false,";
    json += "\"message\":\"" + pingResultMsg + "\"";
  } else if (gotPingResult) {
    json += "\"success\":false,";
    json += "\"message\":\"" + pingResultMsg + "\"";
  } else {
    json += "\"success\":false,";
    json += "\"message\":\"操作超时，未收到Ping结果\"";
  }
  json += "}";
  
  server.send(200, "application/json", json);
}

// 处理保存配置请求
void handleSave() {
  if (!checkAuth()) return;

  // 1. 账号管理表单：更新 Web 登录凭据
  if (server.hasArg("webUser")) {
    String newWebUser = server.arg("webUser");
    if (newWebUser.length() == 0) newWebUser = DEFAULT_WEB_USER;
    config.webUser = newWebUser;
  }
  if (server.hasArg("webPass")) {
    String newWebPass = server.arg("webPass");
    if (newWebPass.length() == 0) newWebPass = DEFAULT_WEB_PASS;
    config.webPass = newWebPass;
  }
  //==========用户自建esim通讯服务器===========
  if (server.hasArg("esimProxyMode")) { config.esimProxyMode = server.arg("esimProxyMode").toInt(); }
  if (server.hasArg("esimProxyUrl")) { config.esimProxyUrl = server.arg("esimProxyUrl"); }
  if (server.hasArg("esimLpacTarget")) {config.esimLpacTarget = server.arg("esimLpacTarget");}
  // ============ 【WiFi 独立表单参数拦截】 ============
  bool hasNewWifi = false;
  if (server.hasArg("wifiSsid") && server.arg("wifiSsid").length() > 0) {
    config.wifiSsid = server.arg("wifiSsid");
    config.wifiPass = server.hasArg("wifiPass") ? server.arg("wifiPass") : "";
    logCaptureLn("网页端收到新 WiFi 配置，已成功保存进系统类。");
    hasNewWifi = true;
  }
  // ===================================================

  // 2. 邮件通知表单更新
  if (server.hasArg("smtpServer")) { config.smtpServer = server.arg("smtpServer"); }
  if (server.hasArg("smtpPort")) { config.smtpPort = server.arg("smtpPort").toInt(); if (config.smtpPort == 0) config.smtpPort = 465; }
  if (server.hasArg("smtpUser")) { config.smtpUser = server.arg("smtpUser"); }
  if (server.hasArg("smtpPass")) { config.smtpPass = server.arg("smtpPass"); }
  if (server.hasArg("smtpSendTo")) { config.smtpSendTo = server.arg("smtpSendTo"); }

  // 3. 管理员 & 黑名单表单更新
  if (server.hasArg("adminPhone")) { config.adminPhone = server.arg("adminPhone"); }
  if (server.hasArg("numberBlackList")) { config.numberBlackList = server.arg("numberBlackList"); }
// 【新增】接收网页传来的备用号码
  if (server.hasArg("manualPhone")) { config.manualPhone = server.arg("manualPhone"); }
// 【新增】接收网页传来的设备名称  
  if (server.hasArg("deviceName")) {
config.deviceName = server.arg("deviceName");
config.deviceName.trim();
if (config.deviceName.length() > 32) config.deviceName = config.deviceName.substring(0, 32);
}
  // 4. 推送通道配置循环更新
  for (int i = 0; i < MAX_PUSH_CHANNELS; i++) {
    String idx = String(i);
    String enKey = "push" + idx + "en"; String typeKey = "push" + idx + "type"; String urlKey = "push" + idx + "url";
    String nameKey = "push" + idx + "name"; String k1Key = "push" + idx + "key1"; String k2Key = "push" + idx + "key2"; String bodyKey = "push" + idx + "body";
    if (server.hasArg(enKey) || server.hasArg(typeKey) || server.hasArg(urlKey) || server.hasArg(nameKey) || server.hasArg(k1Key) || server.hasArg(k2Key) || server.hasArg(bodyKey)) {
      config.pushChannels[i].enabled = server.hasArg(enKey) && server.arg(enKey) == "on";
      if (server.hasArg(typeKey)) { int typeVal = server.arg(typeKey).toInt(); if (isValidPushType(typeVal)) { config.pushChannels[i].type = (PushType)typeVal; } }
      config.pushChannels[i].url = server.arg(urlKey); config.pushChannels[i].name = server.arg(nameKey);
      config.pushChannels[i].key1 = server.arg(k1Key); config.pushChannels[i].key2 = server.arg(k2Key); config.pushChannels[i].customBody = server.arg(bodyKey);
      if (config.pushChannels[i].name.length() == 0) { config.pushChannels[i].name = "通道" + String(i + 1); }
    }
  }
  
  // 持久化保存至 NVS Flash 闪存
  saveConfig();
  configValid = isConfigValid();
  
  // 5. 动态构建提示页面
  String html;
  if (hasNewWifi) {
    html = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
  <meta charset="UTF-8">
  <title>保存并重启</title>
  <style>
    body { font-family: Arial, sans-serif; text-align: center; padding-top: 100px; background: #f5f5f5; }
    .success { background: #0070f3; color: white; padding: 25px; border-radius: 10px; display: inline-block; max-width: 500px; line-height: 1.6; }
  </style>
</head>
<body>
  <div class="success">
    <h2>🌐 网络配置保存成功！</h2>
    <p>设备正在重启以无缝接入新选定的 WiFi 网络，当前管理页面即将断开...</p>
    <p>请将您的手机重新接回原本的正常网络。大约 15 秒后，系统将自动读取新无线记忆联网。</p>
  </div>
</body>
</html>
)rawliteral";
  } else {
    html = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
  <meta charset="UTF-8">
  <meta http-equiv="refresh" content="3;url=/">
  <title>保存成功</title>
  <style>
    body { font-family: Arial, sans-serif; text-align: center; padding-top: 100px; background: #f5f5f5; }
    .success { background: #4CAF50; color: white; padding: 20px; border-radius: 10px; display: inline-block; }
  </style>
</head>
<body>
  <div class="success">
    <h2>✅ 配置保存成功！</h2>
    <p>3秒后自动返回主配置页面...</p>
    <p>如果修改了账号密码，请使用新的凭据重新登录。</p>
  </div>
</body>
</html>
)rawliteral";
  }

  // 🔑 关键修复点：无论哪种保存，都必须先把构建好的 html 发送给浏览器回包！
  server.send(200, "text/html", html);
  
  // 【核心修复】：在发邮件之前，强制让系统重新读取并更新内存中的全局号码！
  extern void refreshLocalPhoneNumber();
  refreshLocalPhoneNumber();

  // 6. 如果配置有效，异步发送开机邮件通知
  if (configValid) {
    logCaptureLn(String("配置有效，发送启动通知..."));
    String subject = "短信转发器配置已更新"; 
    String body = "设备配置已更新\n";
    body += "本机号码: " + localPhoneNumber + "\n";
    body += "设备地址: " + getDeviceUrl();
    //String body = "设备配置已更新\n设备地址: " + getDeviceUrl();
    sendEmailNotification(subject.c_str(), body.c_str());
  }

  // 7. 只有在真正修改了 WiFi 时，才执行硬件延迟重启
  if (hasNewWifi) {
    logCaptureLn("✓ 检测到网络环境变更，2 秒后将重启硬件无缝连网！");
    delay(2000);
    ESP.restart();
  }
}
// 处理日志查询请求 — 返回环形缓冲区中的日志行
void handleLog() {
  if (!checkAuth()) return;

  String json = "[";
  int total = logBufCount;
  int start = total < LOG_BUF_SIZE ? 0 : logBufIdx;
  for (int i = 0; i < total; i++) {
    int pos = (start + i) % LOG_BUF_SIZE;
    if (i > 0) json += ",";
    json += "\"" + jsonEscape(logBuffer[pos]) + "\"";
  }
  json += "]";
  server.send(200, "application/json", json);
}

// 模组控制命令
void handleModem() {
  if (!checkAuth()) return;

  // 防止重入：modemInit() 内部会调 server.handleClient()，
  // 若浏览器超时重试会导致嵌套调用，最终拖垮 WiFi
  static bool busy = false;
  if (busy) {
    server.send(429, "application/json", "{\"success\":false,\"message\":\"模组正忙，请稍后重试\"}");
    return;
  }
  busy = true;

  String action = server.arg("action");
  String json = "{";
  bool success = false;
  String message = "";

if (action == "restart") {
    // AT 软重启 — 先响应浏览器
    logCaptureLn(String("网页端请求软重启模组..."));
    server.send(200, "application/json", "{\"success\":true,\"message\":\"正在软重启模组，请等待约 15 秒后刷新页面\"}");
    
    String resp = sendATCommand("AT+CFUN=1,1", 15000);
    success = (resp.indexOf("OK") >= 0);
    message = success ? "模组软重启指令已发送" : "软重启指令发送失败";
    logCaptureLn(String(message + ": " + resp));
    busy = false;
    return;
  }
  else if (action == "init") {
    // ============ 【核心新增接口】 ============
    // 专门用于前端轮询探测到模组开机后，呼叫此接口恢复短信配置
    logCaptureLn(String("网页端请求重新初始化模组配置..."));
    modemInit(); 
    server.send(200, "application/json", "{\"success\":true,\"message\":\"模组环境重新配置完成\"}");
    return;
  }
  else if (action == "hardreset") {
    // EN 引脚断电重启（内部已调用 modemInit()）
    logCaptureLn(String("网页端请求硬重启模组..."));
    server.send(200, "application/json", "{\"success\":true,\"message\":\"正在硬重启模组，请等待约 15 秒后刷新页面\"}");
    resetModule();
    return;
  }
  else if (action == "signal") {
    logCaptureLn(String("网页端查询信号: AT+CSQ"));
    String resp = sendATCommand("AT+CSQ", 3000);
    int csqIdx = resp.indexOf("+CSQ:");
    if (csqIdx >= 0) {
      String csqLine = resp.substring(csqIdx);
      csqLine = csqLine.substring(0, csqLine.indexOf('\n'));
      csqLine.trim();
      int commaIdx = csqLine.indexOf(',');
      if (commaIdx >= 0) {
        int rssi = csqLine.substring(csqLine.indexOf(':') + 1, commaIdx).toInt();
        int ber = csqLine.substring(commaIdx + 1).toInt();
        int dbm = (rssi == 99) ? -999 : (-113 + rssi * 2);
        String quality;
        if (rssi >= 19) quality = "优秀";
        else if (rssi >= 14) quality = "良好";
        else if (rssi >= 10) quality = "一般";
        else if (rssi >= 5) quality = "较差";
        else quality = "很差";
        message = "RSRP: " + String(dbm) + " dBm (" + quality + "), RSSI: " + String(rssi) + ", BER: " + String(ber);
        success = true;
      }
    }
    if (!success) message = "无法获取信号: " + resp;
  }
  else if (action == "operator") {
    logCaptureLn(String("网页端查询运营商: AT+COPS?"));
    String resp = sendATCommand("AT+COPS?", 5000);
    int copsIdx = resp.indexOf("+COPS:");
    if (copsIdx >= 0) {
      String copsLine = resp.substring(copsIdx);
      copsLine = copsLine.substring(0, copsLine.indexOf('\n'));
      copsLine.trim();
      int q1 = copsLine.indexOf('"');
      int q2 = copsLine.indexOf('"', q1 + 1);
      if (q1 >= 0 && q2 >= 0) {
        message = copsLine.substring(q1 + 1, q2);
        success = true;
      } else {
        message = copsLine;
        success = true;
      }
    }
    if (!success) message = "无法获取运营商: " + resp;
  }
  else if (action == "imei") {
    logCaptureLn(String("网页端查询IMEI: AT+GSN"));
    String resp = sendATCommand("AT+GSN", 3000);
    resp.trim();
    int okIdx = resp.lastIndexOf("OK");
    if (okIdx > 0) resp = resp.substring(0, okIdx);
    int gsnIdx = resp.indexOf("AT+GSN");
    if (gsnIdx >= 0) resp = resp.substring(gsnIdx + 6);
    resp.trim();
    if (resp.length() > 0) {
      message = resp;
      success = true;
    } else {
      message = "无法获取 IMEI";
    }
  }
  else if (action.startsWith("operator_")) {
    String name;
    String cmd;
    if (action == "operator_auto") {
      name = "自动选网";
      cmd = "AT+COPS=0";
    } else if (action == "operator_cmcc") {
      name = "中国移动";
      cmd = "AT+COPS=1,2,\"46000\"";
    } else if (action == "operator_cucc") {
      name = "中国联通";
      cmd = "AT+COPS=1,2,\"46001\"";
    } else if (action == "operator_ctcc") {
      name = "中国电信";
      cmd = "AT+COPS=1,2,\"46003\"";
    } else if (action == "operator_cb") {
      name = "中国广电";
      cmd = "AT+COPS=1,2,\"46015\"";
    }

    if (cmd.length() > 0) {
      logCaptureLn(String("网页端切换运营商网络: ") + name + " -> " + cmd);
      String resp = sendATCommand(cmd.c_str(), 60000);
      logCaptureLn(String("COPS设置响应: " + resp));
      if (resp.indexOf("OK") >= 0) {
        success = true;
        message = "已提交注册到 " + name;
        String cops = sendATCommand("AT+COPS?", 5000);
        logCaptureLn(String("COPS查询响应: " + cops));
        if (cops.indexOf("+COPS:") >= 0) {
          message += "<br>当前: " + cops;
        }
      } else {
        message = name + " 注册失败: " + resp;
      }
    } else {
      message = "未知运营商切换操作: " + action;
    }
  }
  else {
    message = "未知操作: " + action;
  }

  json += "\"success\":" + String(success ? "true" : "false") + ",";
  json += "\"message\":\"" + jsonEscape(message) + "\"";
  json += "}";
  busy = false;
  server.send(200, "application/json", json);
}

// WiFi 重启
void handleWifi() {
  if (!checkAuth()) return;

  static bool busy = false;
  if (busy) {
    server.send(429, "application/json", "{\"success\":false,\"message\":\"WiFi正忙，请稍后重试\"}");
    return;
  }
  busy = true;

  String action = server.arg("action");
  if (action == "restart") {
    logCaptureLn(String("网页端请求重启WiFi..."));
    server.send(200, "application/json", "{\"success\":true,\"message\":\"WiFi 正在重启，请等待约 5 秒后刷新页面\"}");
    WiFi.disconnect(true);
    delay(500);
    WiFi.setSleep(false);
    WiFi.setAutoReconnect(true);
    WiFi.setScanMethod(WIFI_FAST_SCAN);
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    logCaptureLn(String("正在重新连接WiFi: " + String(WIFI_SSID)));
    unsigned long start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < 15000) {
      delay(50);
      server.handleClient();
    }
    if (WiFi.status() == WL_CONNECTED) {
      logCaptureLn(String("WiFi 重连成功, IP: " + WiFi.localIP().toString()));
    } else {
      logCaptureLn(String("WiFi 重连失败，将在后台持续尝试"));
    }
  } else {
    server.send(200, "application/json", "{\"success\":false,\"message\":\"未知操作\"}");
  }
  busy = false;
}

// eSIM Management
void handleESim() {
  if (!checkAuth()) return;

  static bool busy = false;
  if (busy) {
    server.send(429, "application/json", "{\"success\":false,\"message\":\"eSIM 正忙，请稍后重试\"}");
    return;
  }
  busy = true;
  
  String action = server.arg("action");
  String json = "{";
  bool success = false;
  String message = "";
  String profiles = "";
  int count = 0;
  
  if (action == "info") {
    logCaptureLn(String("网页端查询eSIM信息..."));
    
    char eid[40];
    if (esimGetEID(eid, sizeof(eid))) {
      success = true;
      message += "<tr><td>EID</td><td>" + String(eid) + "</td></tr>";
      
      int notifCount;
      if (esimGetNotificationCount(&notifCount)) {
        message += "<tr><td>待处理通知</td><td>" + String(notifCount) + "</td></tr>";
      }
      
      ESimProfile profiles[10];
      int profileCount = esimGetProfiles(profiles, 10);
      message += "<tr><td>配置文件数量</td><td>" + String(profileCount) + "</td></tr>";
    } else {
      message = esimGetLastError();
    }
  }
  else if (action == "list") {
#if ESIM_PROFILE_LOG
    unsigned long listStarted = millis();
#endif
    logCaptureLn(String("网页端获取eSIM配置列表..."));
    
    ESimProfile profileList[10];
#if ESIM_PROFILE_LOG
    unsigned long callStarted = millis();
#endif
    count = esimGetProfiles(profileList, 10);
#if ESIM_PROFILE_LOG
    logCaptureLn(String("网页端eSIM list 调用完成: count=") + String(count) +
                 ", elapsed=" + String(millis() - callStarted) + " ms");
#endif
    
    if (count >= 0) {
      success = true;
#if ESIM_PROFILE_LOG
      unsigned long jsonStarted = millis();
#endif
      profiles = "[";
      for (int i = 0; i < count; i++) {
        if (i > 0) profiles += ",";
        profiles += "{";
        profiles += "\"iccid\":\"" + jsonEscape(String(profileList[i].iccid)) + "\",";
        profiles += "\"nickname\":\"" + jsonEscape(String(profileList[i].nickname)) + "\",";
        profiles += "\"state\":" + String(profileList[i].state) + ",";
        profiles += "\"profileClass\":" + String(profileList[i].profileClass) + ",";
        profiles += "\"serviceProviderName\":\"" + jsonEscape(String(profileList[i].serviceProviderName)) + "\",";
        profiles += "\"profileName\":\"" + jsonEscape(String(profileList[i].profileName)) + "\"";
        profiles += "}";
      }
      profiles += "]";
      message = "成功获取配置列表";
#if ESIM_PROFILE_LOG
      logCaptureLn(String("网页端eSIM list JSON构造完成: len=") + String(profiles.length()) +
                   ", elapsed=" + String(millis() - jsonStarted) + " ms");
#endif
    } else {
      message = esimGetLastError();
    }
#if ESIM_PROFILE_LOG
    logCaptureLn(String("网页端eSIM list 总耗时: ") + String(millis() - listStarted) + " ms");
#endif
  }
  else if (action == "enable") {
    String iccid = server.arg("iccid");
    logCaptureLn(String("网页端启用eSIM配置: ") + iccid);
    
    if (esimEnableProfile(iccid.c_str())) {
      success = true;
      message = "eSIM配置已启用: " + iccid;
    } else {
      message = esimGetLastError();
    }
  }
  else if (action == "switch") {
    String iccid = server.arg("iccid");
    logCaptureLn(String("网页端切换eSIM配置: ") + iccid);

    if (esimSwitchProfile(iccid.c_str())) {
      success = true;
      message = "eSIM配置已切换: " + iccid;
    } else {
      message = esimGetLastError();
    }
  }
  else if (action == "disable") {
    String iccid = server.arg("iccid");
    logCaptureLn(String("网页端禁用eSIM配置: ") + iccid);
    
    if (esimDisableProfile(iccid.c_str())) {
      success = true;
      message = "eSIM配置已禁用: " + iccid;
    } else {
      message = esimGetLastError();
    }
  }
  else if (action == "delete") {
    String iccid = server.arg("iccid");
    logCaptureLn(String("网页端删除eSIM配置: ") + iccid);
    
    if (esimDeleteProfile(iccid.c_str())) {
      success = true;
      message = "eSIM配置已删除: " + iccid;
    } else {
      message = esimGetLastError();
    }
  }
  else if (action == "setnickname") {
    String iccid = server.arg("iccid");
    String nickname = server.arg("nickname");
    logCaptureLn(String("网页端请求修改eSIM昵称: ") + iccid + " -> " + nickname);
    
    if (esimSetNickname(iccid.c_str(), nickname.c_str())) {
      success = true;
      message = "eSIM 昵称修改成功";
    } else {
      message = esimGetLastError();
    }
  }
  else if (action == "notifcount") {
    logCaptureLn(String("网页端查询eSIM通知数量..."));
    
    int notifCount;
    if (esimGetNotificationCount(&notifCount)) {
      success = true;
      message = "待处理通知数量: " + String(notifCount);
    } else {
      message = esimGetLastError();
    }
  }
  else if (action == "notifretrieve") {
    logCaptureLn(String("网页端获取eSIM待处理通知..."));
    String htmlTable;
    // 调用我们在 esim.cpp 中新增的函数
    if (esimRetrieveNotifications(htmlTable)) {
      success = true;
      message = htmlTable; // 直接将生成的 HTML 表格塞进 JSON message 里
    } else {
      success = false;
      message = esimGetLastError();
    }
  }
  else if (action == "notifclear") {
    logCaptureLn(String("网页端请求强制清理eSIM通知..."));
    int clearedCount = 0;
    if (esimClearAllNotifications(&clearedCount)) {
      success = true;
      if (clearedCount > 0) {
        message = "成功清理了 " + String(clearedCount) + " 条通知！";
      } else {
        message = "卡内没有需要清理的通知。";
      }
    } else {
      success = false;
      message = esimGetLastError();
    }
  }
  else if (action == "notifprocess") {
    logCaptureLn(String("网页端请求一键上报并释放eSIM配置..."));
    String htmlLog;
    if (esimProcessNotifications(htmlLog)) {
      success = true;
      message = htmlLog;
    } else {
      success = false;
      message = esimGetLastError();
    }
  }
  else {
    message = "未知操作: " + action;
  }
  
  json += "\"success\":" + String(success ? "true" : "false") + ",";
  json += "\"message\":\"" + jsonEscape(message) + "\"";
  if (profiles.length() > 0) {
    json += ",\"profiles\":" + profiles;
    json += ",\"count\":" + String(count);
  }
  json += "}";
  
  server.send(200, "application/json", json);
  busy = false;
}
// 处理自动保号配置保存请求
void handleSetAutoSms() {
  if (!checkAuth()) return; // 保持你项目的安全风格，先校验登录

  // 1. 处理 Checkbox
  config.autoSms.enabled = server.hasArg("autoSmsEnabled");

  // 2. 处理目标号码
  if (server.hasArg("autoSmsTargetNumber")) {
      String target = server.arg("autoSmsTargetNumber");
      strncpy(config.autoSms.targetNumber, target.c_str(), sizeof(config.autoSms.targetNumber) - 1);
      config.autoSms.targetNumber[sizeof(config.autoSms.targetNumber) - 1] = '\0';
  }

  // 3. 处理短信内容
  if (server.hasArg("autoSmsMessage")) {
      String msg = server.arg("autoSmsMessage");
      strncpy(config.autoSms.message, msg.c_str(), sizeof(config.autoSms.message) - 1);
      config.autoSms.message[sizeof(config.autoSms.message) - 1] = '\0';
  }

  // 4. 处理间隔天数
  if (server.hasArg("autoSmsIntervalDays")) {
      config.autoSms.intervalDays = server.arg("autoSmsIntervalDays").toInt();
  }

  // 5. 处理上次发送日期 (将 YYYY-MM-DD 转换为 Unix 时间戳)
  if (server.hasArg("autoSmsLastSentDate")) {
      String dateStr = server.arg("autoSmsLastSentDate");
      dateStr.trim();
      
      if (dateStr.length() == 10) { // 标准格式：YYYY-MM-DD
          struct tm t = {0};
          t.tm_year = dateStr.substring(0, 4).toInt() - 1900; // 年份从 1900 开始算
          t.tm_mon  = dateStr.substring(5, 7).toInt() - 1;    // 月份从 0 开始算
          t.tm_mday = dateStr.substring(8, 10).toInt();
          t.tm_hour = 0; // 默认设为当日凌晨 0点
          t.tm_min  = 0;
          t.tm_sec  = 0;
          
          config.autoSms.lastSentTime = mktime(&t); // 转换回 Unix 时间戳
      } else if (dateStr.length() == 0) {
          config.autoSms.lastSentTime = 0; // 允许用户清空该字段
      }
  }

  // 6. 保存配置到闪存
  saveConfig();

  // 7. 返回弹窗提示并返回上一页
  server.send(200, "text/html", "<meta charset=\"UTF-8\"><script>alert('自动保号配置保存成功！');history.back();</script>");
}