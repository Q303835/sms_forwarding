#include "push.h"
#include "web_handlers.h"
#include "config.h"
#include "web_handlers.h"
#include <HTTPClient.h>
#include <mbedtls/md.h>
#include <mbedtls/base64.h>
#include <sys/time.h>

// 发送邮件通知函数
void sendEmailNotification(const char* subject, const char* body) {
  if (config.smtpServer.length() == 0 || config.smtpUser.length() == 0 ||
      config.smtpPass.length() == 0 || config.smtpSendTo.length() == 0) {
    logCaptureLn(String("邮件配置不完整，跳过发送"));
    return;
  }

  auto statusCallback = [](SMTPStatus status) {
    //logCaptureLn(String(status.text));
    (void)status;
  };
  smtp.connect(config.smtpServer.c_str(), config.smtpPort, statusCallback);
  if (smtp.isConnected()) {
    smtp.authenticate(config.smtpUser.c_str(), config.smtpPass.c_str(), readymail_auth_password);

    SMTPMessage msg;
    String from = "sms notify <"; from += config.smtpUser; from += ">";
    msg.headers.add(rfc822_from, from.c_str());
    String to = "your_email <"; to += config.smtpSendTo; to += ">";
    msg.headers.add(rfc822_to, to.c_str());
    msg.headers.add(rfc822_subject, subject);
    msg.text.body(body);
    msg.timestamp = time(nullptr);
    smtp.send(msg);
    logCaptureLn(String("邮件发送完成"));
  } else {
    logCaptureLn(String("邮件服务器连接失败"));
  }
}

// URL编码辅助函数
String urlEncode(const String& str) {
  String encoded = "";
  char c;
  char code0;
  char code1;
  for (unsigned int i = 0; i < str.length(); i++) {
    c = str.charAt(i);
    if (c == ' ') {
      encoded += '+';
    } else if (isalnum(c)) {
      encoded += c;
    } else {
      code1 = (c & 0xf) + '0';
      if ((c & 0xf) > 9) code1 = (c & 0xf) - 10 + 'A';
      c = (c >> 4) & 0xf;
      code0 = c + '0';
      if (c > 9) code0 = c - 10 + 'A';
      encoded += '%';
      encoded += code0;
      encoded += code1;
    }
  }
  return encoded;
}

// 获取当前UTC毫秒级时间戳（用于钉钉签名）
int64_t getUtcMillis() {
  struct timeval tv;
  if (gettimeofday(&tv, NULL) == 0) {
    return (int64_t)tv.tv_sec * 1000LL + tv.tv_usec / 1000;
  }
  // 如果获取失败，使用time()函数
  return (int64_t)time(nullptr) * 1000LL;
}
// 飞书加签：sign = base64(HMAC-SHA256(secret, timestamp + "\n" + secret))，注意不做 urlEncode
String feishuSign(const String& secret, int64_t timestamp) {
  String stringToSign = String(timestamp) + "\n" + secret;
  unsigned char hmac[32];
  mbedtls_md_context_t ctx;
  mbedtls_md_init(&ctx);
  mbedtls_md_setup(&ctx, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1);
  mbedtls_md_hmac_starts(&ctx, (const unsigned char*)secret.c_str(), secret.length());
  mbedtls_md_hmac_update(&ctx, (const unsigned char*)stringToSign.c_str(), stringToSign.length());
  mbedtls_md_hmac_finish(&ctx, hmac);
  mbedtls_md_free(&ctx);
  unsigned char b64buf[64];
  size_t b64len = 0;
  mbedtls_base64_encode(b64buf, sizeof(b64buf), &b64len, hmac, 32);
  return String((char*)b64buf);
}
// 钉钉加签：sign = urlEncode(base64(HMAC-SHA256(secret, timestamp + "\n" + secret)))
String dingtalkSign(const String& secret, int64_t timestamp) {
  String stringToSign = String(timestamp) + "\n" + secret;
  unsigned char hmac[32];
  mbedtls_md_context_t ctx;
  mbedtls_md_init(&ctx);
  mbedtls_md_setup(&ctx, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1);
  mbedtls_md_hmac_starts(&ctx, (const unsigned char*)secret.c_str(), secret.length());
  mbedtls_md_hmac_update(&ctx, (const unsigned char*)stringToSign.c_str(), stringToSign.length());
  mbedtls_md_hmac_finish(&ctx, hmac);
  mbedtls_md_free(&ctx);
  unsigned char b64buf[64];
  size_t b64len = 0;
  mbedtls_base64_encode(b64buf, sizeof(b64buf), &b64len, hmac, 32);
  return urlEncode(String((char*)b64buf));
}
// JSON转义函数
String jsonEscape(const String& str) {
  String result = "";
  for (unsigned int i = 0; i < str.length(); i++) {
    char c = str.charAt(i);
    if (c == '"') result += "\\\"";
    else if (c == '\\') result += "\\\\";
    else if (c == '\n') result += "\\n";
    else if (c == '\r') result += "\\r";
    else if (c == '\t') result += "\\t";
    else result += c;
  }
  return result;
}

// 发送单个推送通道
void sendToChannel(const PushChannel& channel, const char* sender, const char* message, const char* timestamp) {
  if (!channel.enabled) return;

  // 对于某些推送方式，URL可以为空（使用默认URL）
  bool needUrl = (channel.type == PUSH_TYPE_POST_JSON || channel.type == PUSH_TYPE_BARK ||
                  channel.type == PUSH_TYPE_GET || channel.type == PUSH_TYPE_DINGTALK ||
                  channel.type == PUSH_TYPE_CUSTOM);
  if (needUrl && channel.url.length() == 0) return;

  HTTPClient http;
  String channelName = channel.name.length() > 0 ? channel.name : ("通道" + String(channel.type));
  logCaptureLn(String("发送到推送通道: " + channelName));

  int httpCode = 0;
  String senderEscaped = jsonEscape(String(sender));
  String messageEscaped = jsonEscape(String(message));
  String timestampEscaped = jsonEscape(String(timestamp));

  switch (channel.type) {
    case PUSH_TYPE_POST_JSON: {
      // 标准POST JSON格式
      http.begin(channel.url);
      http.addHeader("Content-Type", "application/json");
      String jsonData = "{";
      jsonData += "\"sender\":\"" + senderEscaped + "\",";
      jsonData += "\"message\":\"" + messageEscaped + "\",";
      jsonData += "\"timestamp\":\"" + timestampEscaped + "\"";
      jsonData += "}";
      logCaptureLn(String("POST JSON: " + jsonData));
      httpCode = http.POST(jsonData);
      break;
    }

    case PUSH_TYPE_BARK: {
      // Bark推送格式
      http.begin(channel.url);
      http.addHeader("Content-Type", "application/json");
      String jsonData = "{";
      jsonData += "\"title\":\"" + senderEscaped + "\",";
      jsonData += "\"body\":\"" + messageEscaped + "\"";
      jsonData += "}";
      logCaptureLn(String("BARK JSON: " + jsonData));
      httpCode = http.POST(jsonData);
      break;
    }

    case PUSH_TYPE_GET: {
      // GET请求，参数放URL里
      String getUrl = channel.url;
      if (getUrl.indexOf('?') == -1) {
        getUrl += "?";
      } else {
        getUrl += "&";
      }
      getUrl += "sender=" + urlEncode(String(sender));
      getUrl += "&message=" + urlEncode(String(message));
      getUrl += "&timestamp=" + urlEncode(String(timestamp));
      logCaptureLn(String("GET URL: " + getUrl));
      http.begin(getUrl);
      httpCode = http.GET();
      break;
    }

    case PUSH_TYPE_DINGTALK: {
      //  钉钉机器人：URL 是 webhook，参数1 是加签 Secret（可选）
      //  注意：如果钉钉机器人安全设置选的是“加签”，参数1 就得填 Secret；选的是“关键词”或“IP白名单”，参数1 留空就行。
      String dingUrl = channel.url;
      if (channel.key1.length() > 0) {
        int64_t ts = getUtcMillis();
        String sign = dingtalkSign(channel.key1, ts);
        dingUrl += (dingUrl.indexOf('?') == -1 ? "?" : "&");
        dingUrl += "timestamp=" + String(ts) + "&sign=" + sign;
      }
      http.begin(dingUrl);
      http.addHeader("Content-Type", "application/json");
      String jsonData = "{";
      jsonData += "\"msgtype\":\"text\",";
      jsonData += "\"text\":{\"content\":\"短信来自: " + senderEscaped + "\\n" + messageEscaped + "\"},";
      jsonData += "\"at\":{\"isAtAll\":false}";
      jsonData += "}";
      logCaptureLn(String("DingTalk: " + jsonData));
      httpCode = http.POST(jsonData);
      break;
    }

    case PUSH_TYPE_PUSHPLUS: {
      // PushPlus：参数1 是 token，URL 留空用默认地址，参数2 是发送渠道（wechat 等，可空）
      // 这里参数1 必须填 token，不然 isPushChannelValid() 会直接判定这个通道无效，根本不会调用
      String pushUrl = channel.url.length() > 0 ? channel.url : "https://www.pushplus.plus/send";
      http.begin(pushUrl);
      http.addHeader("Content-Type", "application/json");
      String jsonData = "{";
      jsonData += "\"token\":\"" + jsonEscape(channel.key1) + "\",";
      jsonData += "\"title\":\"短信来自: " + senderEscaped + "\",";
      jsonData += "\"content\":\"" + messageEscaped + "\",";
      jsonData += "\"template\":\"txt\"";
      if (channel.key2.length() > 0) {
        jsonData += ",\"channel\":\"" + jsonEscape(channel.key2) + "\"";
      }
      jsonData += "}";
      logCaptureLn(String("PushPlus: " + jsonData));
      httpCode = http.POST(jsonData);
      break;
    }

    case PUSH_TYPE_SERVERCHAN: {
      // Server酱：参数1 是 SendKey，如 SCTxxxx，URL 留空
      String scUrl;
      if (channel.key1.startsWith("http")) {
        scUrl = channel.key1;
      } else {
        scUrl = "https://sctapi.ftqq.com/" + channel.key1 + ".send";
      }
      http.begin(scUrl);
      http.addHeader("Content-Type", "application/x-www-form-urlencoded");
      String postData = "title=" + urlEncode("短信来自: " + String(sender));
      postData += "&desp=" + urlEncode(String(message));
      logCaptureLn(String("ServerChan: " + scUrl));
      httpCode = http.POST(postData);
      break;
    }

    case PUSH_TYPE_CUSTOM: {
      // 自定义模板
      if (channel.customBody.length() == 0) {
        logCaptureLn(String("自定义模板为空，跳过"));
        return;
      }
      http.begin(channel.url);
      http.addHeader("Content-Type", "application/json");
      String body = channel.customBody;
      body.replace("{sender}", senderEscaped);
      body.replace("{message}", messageEscaped);
      body.replace("{timestamp}", timestampEscaped);
      logCaptureLn(String("自定义: " + body));
      httpCode = http.POST(body);
      break;
    }

    case PUSH_TYPE_FEISHU: {
  // 飞书机器人：URL 是 webhook，参数1 是签名密钥（可选）
      http.begin(channel.url);
      http.addHeader("Content-Type", "application/json");
      String jsonData = "{";
      jsonData += "\"msg_type\":\"text\",";
      if (channel.key1.length() > 0) {
        int64_t ts = time(nullptr);
        jsonData += "\"timestamp\":\"" + String(ts) + "\",";
        jsonData += "\"sign\":\"" + feishuSign(channel.key1, ts) + "\",";
      }
      jsonData += "\"content\":{\"text\":\"短信来自: " + senderEscaped + "\\n" + messageEscaped + "\"}";
      jsonData += "}";
      logCaptureLn(String("Feishu: " + jsonData));
      httpCode = http.POST(jsonData);
      break;
    }

   case PUSH_TYPE_GOTIFY: {
      // Gotify 推送
      // 先去掉 URL 里 ? 后面的参数，防止 priority= 写进 URL 后拼坏地址
      String baseUrl = channel.url;
      int qIdx = baseUrl.indexOf('?');
      if (qIdx != -1) baseUrl = baseUrl.substring(0, qIdx);
      String gotifyUrl = baseUrl;
      // 确保URL以/结尾
      if (!gotifyUrl.endsWith("/")) gotifyUrl += "/";
      gotifyUrl += "message?token=" + channel.key1;

      // 优先级：优先读网页上“参数2”那个框，其次才读 URL 里的 priority=
      int priority = 5; // 默认值设为 5
      if (channel.key2.length() > 0) {
        int val = channel.key2.toInt();
        if (val >= 0 && val <= 10) priority = val;
      } else {
        int pIdx = channel.url.indexOf("priority=");
        if (pIdx != -1) {
          int val = channel.url.substring(pIdx + 9).toInt();
          if (val >= 0 && val <= 10) priority = val;
        }
      }
      // ----------------------------------------

      http.begin(gotifyUrl);
      http.addHeader("Content-Type", "application/json");
      String jsonData = "{";
      jsonData += "\"title\":\"短信来自: " + senderEscaped + "\",";
      jsonData += "\"message\":\"" + messageEscaped + "\",";
      //jsonData += "\"message\":\"" + messageEscaped + "\\n\\n时间: " + timestampEscaped + "\",";
      jsonData += "\"priority\":" + String(priority); // 动态填入优先级
      jsonData += "}";

      logCaptureLn(String("Gotify: " + jsonData));
      httpCode = http.POST(jsonData);
      break;
    }

    default:
      logCaptureLn(String("未知推送类型"));
      return;
  }

  if (httpCode > 0) {
    logCaptureF("[%s] 响应码: %d\n", channelName.c_str(), httpCode);
    if (httpCode == HTTP_CODE_OK || httpCode == HTTP_CODE_CREATED) {
      String response = http.getString();
      logCaptureLn(String("响应: " + response));
    }
  } else {
    logCaptureF("[%s] HTTP请求失败: %s\n", channelName.c_str(), http.errorToString(httpCode).c_str());
  }
  http.end();
}

// 发送短信到所有启用的推送通道
void sendSMSToServer(const char* sender, const char* message, const char* timestamp) {
  if (WiFi.status() != WL_CONNECTED) {
    logCaptureLn(String("WiFi未连接，跳过推送"));
    return;
  }

  bool hasEnabledChannel = false;
  for (int i = 0; i < MAX_PUSH_CHANNELS; i++) {
    if (isPushChannelValid(config.pushChannels[i])) {
      hasEnabledChannel = true;
      break;
    }
  }

  if (!hasEnabledChannel) {
    logCaptureLn(String("没有启用的推送通道"));
    return;
  }

  logCaptureLn(String("\n=== 开始多通道推送 ==="));
  for (int i = 0; i < MAX_PUSH_CHANNELS; i++) {
    if (isPushChannelValid(config.pushChannels[i])) {
      sendToChannel(config.pushChannels[i], sender, message, timestamp);
      delay(100); // 短暂延迟避免请求过快
    }
  }
  logCaptureLn(String("=== 多通道推送完成 ===\n"));
}
