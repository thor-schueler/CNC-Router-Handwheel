#include <Arduino.h>
#include <ArduinoJson.h>
#include <EEPROM.h>
#include <cctype>
#include "config_page.h"
#include "pwa_assets.h"
#include "../logging/SerialLogger.h"

#define STA_JOIN_ATTEMPTS 2     // tries (about 10 seconds each) to join the stored WiFi before falling back to the access point

const char *assid = ACCESS_POINT_NAME;
const char *asecret = ACCESS_POINT_PWD;
/**
 * @brief The fields of one command on the page, parsed from a name such as "3_CMD", "3_CMD_ALT", "3_CMD_NAME", 
 * "3_CMD_NAME_ALT" or "3_CMD_0X". Same names as the pattern
 *   ([0-9]{1,})_CMD_?(NAME)?_?(ALT)?(0X)?(0Y)?(0Z)?
 * that was used here as a std::regex. That was compiled for every token of the page (about a hundred per page load) and 
 * once per save. A compile needs several KB of internal heap for a moment and a lot of time on the network task; the 
 * lowest free heap of the firmware (under 3 KB) was reached while the page was served.
 * @param s - the name or token
 * @param index - receives the command index (the number in the name minus one)
 * @param name - receives true if the name contains NAME
 * @param alt - receives true if the name contains ALT
 * @param zx - receives true if the name contains 0X
 * @param zy - receives true if the name contains 0Y
 * @param zz - receives true if the name contains 0Z
 * @return true if s is such a name (the whole of it) and the index is valid (0 - 255), false otherwise
 */
static bool parse_command_field(const char* s, int &index, bool &name, bool &alt, bool &zx, bool &zy, bool &zz)
{
  if(s == nullptr || !isdigit((unsigned char)*s)) return false;
  long n = 0;
  while(isdigit((unsigned char)*s))
  {
    n = n * 10 + (*s - '0');
    if(n > 1000) return false;
    s++;
  }
  if(strncmp(s, "_CMD", 4) != 0) return false;
  s += 4;
  if(*s == '_') s++;
  name = strncmp(s, "NAME", 4) == 0;  if(name) s += 4;
  if(*s == '_') s++;
  alt = strncmp(s, "ALT", 3) == 0;    if(alt) s += 3;
  zx = strncmp(s, "0X", 2) == 0;      if(zx) s += 2;
  zy = strncmp(s, "0Y", 2) == 0;      if(zy) s += 2;
  zz = strncmp(s, "0Z", 2) == 0;      if(zz) s += 2;
  if(*s != '\0') return false;
  index = (int)n - 1;
  return index >= 0 && index <= 255;     // the commands are keyed by uint8_t
}

const char *PARAM_INPUT_ssid = "SSID";
const char *PARAM_INPUT_psw = "psw";
const char *PARAM_INPUT_baudrate = "BAUDRATE";
const char *PARAM_INPUT_bt_device_name = "BT_DEVICE_NAME";
const char *PARAM_INPUT_hostname = "HOSTNAME";
const char *PARAM_INPUT_enable_wifi = "ENABLE_WIFI";
const char *PARAM_INPUT_enable_bt = "ENABLE_BT";
const char *PARAM_INPUT_wifi_sleep = "WIFI_SLEEP";
const char *PARAM_INPUT_pause_wifi = "PAUSE_WIFI_WITH_BT";
const char *PARAM_INPUT_wifi_pause_after = "WIFI_PAUSE_AFTER";
const char *PARAM_INPUT_wifi_resume_after = "WIFI_RESUME_AFTER";
const char *PARAM_INPUT_wifi_time_wait = "WIFI_TIME_WAIT";

/**
 * @brief Brings a number of seconds into its range.
 * @param value - the number
 * @param lo - the smallest allowed value
 * @param hi - the largest allowed value
 * @return uint16_t - value, or lo or hi if it is outside
 */
static uint16_t clamp_seconds(long value, long lo, long hi)
{
  return (uint16_t)(value < lo ? lo : (value > hi ? hi : value));
}
const char *PARAM_INPUT_cancel_jog = "CANCEL_JOG";
const char *PARAM_INPUT_accept_status = "ACCEPT_STATUS";
const char *PARAM_INPUT_suppress_logging = "SUPPRESS_LOGGING";
const char *PARAM_INPUT_suppress_status = "SUPPRESS_STATUS";

/**
 * @brief Static web server object.
 * 
 */
AsyncWebServer Config::server = AsyncWebServer(80);

/**
 * @brief Construct a new Config object
 * 
 */
Config::Config()
{
  // initialize the commands array with 12 command slots
  for(int i=0; i<12; i++) this->Commands.emplace(i, Command{"","","","",false,false,false});
}


#pragma region public methods
/**
 * @brief Connects the board to the configured WIFI access point. 
 * 
 * @return true if connection succeeded
 * @return false 
 */
bool Config::Connect_Wifi()
{
  pinMode(LED_BUILTIN, OUTPUT);
  // read configuration from Flash
  if(!this->has_config) this->get_config();
  if(this->ssid.isEmpty())
  {
    Logger.Error("No SSID set. Cannot connect to Wifi");
    delay(500);
    return false;
  }
  if (this->hostname != "") WiFi.setHostname(this->hostname.c_str());
  if (!WiFi.isConnected())
  {
    digitalWrite(LED_BUILTIN, HIGH); 
    if (this->password[0] == '\0') Logger.Info(F("No WiFi password set. Continue without..."));
    WiFi.begin(this->ssid.c_str(), this->password.c_str());
    this->ApplyWifiSleep();
    Logger.Info("");
    for (int i = 0; i <= 20; i += 1)
    {
      delay(500);
      if (WiFi.isConnected())
      {
        this->wifi_connected = true;
        Logger.Info("");
        Logger.Info_f(F("WiFi connected to %s"), ssid.c_str());
        Logger.Info_f(F("IP address: %s"), WiFi.localIP().toString().c_str());
        digitalWrite(LED_BUILTIN, LOW); 
        return true;
      }
    }
    if (!WiFi.isConnected())
    {
      Logger.Error_f(F("Could not connect to WIFI %s..."), ssid.c_str());
      return false;
    }
  }
  return true;
}

/**
 * @brief Initialize config structures from EEPROM
 * @param print - true to print the value, false otherwise
 */
void Config::Initialize(bool print)
{
  if(!this->has_config) this->get_config(print);
}

/**
 * @brief Initialize system time from time server.
 * @param timeout_ms - how long to wait for the time server before giving up
 * @return true if the time was set, false if the time server did not answer in time
 */
bool Config::InitializeTime(uint32_t timeout_ms)
{
  Logger.Info("Setting time using SNTP");
  configTime(GMT_OFFSET_SECS, GMT_OFFSET_SECS_DST, NTP_SERVERS);
  uint32_t started = millis();
  time_t now = time(NULL);
  while (now < UNIX_TIME_NOV_13_2017)
  {
    if(millis() - started >= timeout_ms)
    {
      Logger.Error(F("The time server did not answer. The time is not set."));
      return false;
    }
    delay(500);
    now = time(nullptr);
  }
  Logger.Info("Time initialized!");
  return true;
}

/**
 * @brief Prints the current configuration
 * 
 */
void Config::Print()
{
  //
  // read configuration from Flash
  //
  if(!this->has_config) this->get_config();
  Logger.Info_f(F("Enable WIFI: %s"), this->enable_wifi ? F("Yes") : F("No"));
  Logger.Info_f(F("Hostname: %s"), this->hostname.c_str());  
  Logger.Info_f(F("SSID: %s"), this->ssid.c_str());
  Logger.Info_f(F("SSID Password: %s"), password.length() > 0 ? F("******") : F(""));
  Logger.Info_f(F("Enable Bluetooth: %s"), this->enable_bt ? F("Yes") : F("No"));
  Logger.Info_f(F("Bluetooth Device Name: %s"), this->bt_device_name.c_str());
  Logger.Info_f(F("WIFI sleep: %s"), this->wifi_sleep ? F("Yes") : F("No"));
  Logger.Info_f(F("Pause WIFI with Bluetooth: %s (after %us, resume after %us, time server wait %us)"), 
    this->pause_wifi_with_bt ? F("Yes") : F("No"), (unsigned)this->wifi_pause_after_s, (unsigned)this->wifi_resume_after_s, 
    (unsigned)this->wifi_time_wait_s);
  Logger.Info_f(F("Serial Baud Rate: %u"), baud_rate);
  Logger.Info_f(F("Cancel jog on direction change: %s"), this->cancel_jog_on_change ? F("Yes") : F("No"));
  Logger.Info_f(F("Accept status from host: %s"), this->accept_status ? F("Yes") : F("No"));
  Logger.Info_f(F("Suppress logging: %s"), this->suppress_logging ? F("Yes") : F("No"));
  Logger.Info_f(F("Suppress status: %s"), this->suppress_status ? F("Yes") : F("No"));
  Logger.Info(F("Configured Commands:"));
  for(int idx=0; idx<12; idx++)
    if(Commands[idx]._name_on != "")
      Logger.Info_f(F("     %s"), Commands[idx]._name_on.c_str());
}

/**
 * @brief Brings up the configuration mode: the web server with the configuration page, reachable either through the 
 * configured WiFi (station mode) or, when that is not possible, through an access point of the wheel.
 * With WiFi credentials stored the wheel joins that network as a plain station and serves the page there. When the 
 * credentials are stale (the join fails) or there are none, it falls back to an access point only (no station), so that 
 * new WiFi information can be entered. The access point and the station are never on at the same time: the combination
 * shares one radio and made the page and the host connection noticeably slower.
 * 
 * @return true if the page is served through the configured WiFi
 * @return false if the access point is serving the page
 */
bool Config::StartConfigMode()
{
  if(!this->has_config) this->get_config();

  if(!this->ssid.isEmpty())
  {
    Logger.Info_f(F("Configuration mode: joining WiFi %s as a station..."), this->ssid.c_str());
    WiFi.mode(WIFI_STA);
    this->ApplyWifiSleep();
    for(int attempt = 0; attempt < STA_JOIN_ATTEMPTS && !WiFi.isConnected(); attempt++) this->Connect_Wifi();
    if(WiFi.isConnected())
    {
      this->StartServer();
      Logger.Info_f(F("Configuration page at http://%s/"), WiFi.localIP().toString().c_str());
      return true;
    }
    Logger.Error_f(F("Could not join WiFi %s. Falling back to the access point."), this->ssid.c_str());
    WiFi.disconnect(true, false);                 // drop the station completely, keep the stored credentials
  }
  else
  {
    Logger.Info(F("Configuration mode: no WiFi credentials stored. Starting the access point."));
  }
  this->StartAP();
  return false;
}

/**
 * @brief Starts the access point at the ESP, access point only (no station), and the configuration web server on it.
 * Hosts a website at root (/) to configure the local WiFi. Writes the configuration to the EEPROM of the ESP.
 * The wheel does not connect to any WiFi while the access point is on; after the new WiFi information is saved, restart 
 * the wheel to join it.
 */
void Config::StartAP()
{
  if(!this->has_config) this->get_config();
  
  Logger.Info_f(F("Starting Access Point..."));
  WiFi.mode(WIFI_AP);
  WiFi.softAP(assid, asecret);
  this->wifi_ap_on = true;

  IPAddress IP = WiFi.softAPIP();
  Logger.Info_f(F("AP IP address: %s"), IP.toString().c_str());
  Logger.Info_f(F("ESP Board MAC Address: %s"), WiFi.macAddress().c_str());
  Logger.Info_f(F("AP SSID: %s"), WiFi.softAPSSID().c_str());
  Logger.Info_f(F("AP Passkey: %s"), asecret);

  this->StartServer();
}

/**
 * @brief Registers the routes of the configuration page and starts the web server. Does nothing if it is already running.
 * Works in both station and access point mode.
 */
void Config::StartServer()
{
  if(this->server_started) return;
  this->server_started = true;

  server.onNotFound([](AsyncWebServerRequest *request) {
    Logger.Error_f(F("Requested resource not found: %s"), request->url().c_str());
    request->send(404, "text/plain", "Not found");
  });
  server.on("/", HTTP_GET, [=](AsyncWebServerRequest *request) {
    this->values_saved = request->hasParam("saved");       // set by the redirect that follows a save, see the POST handler
    request->send_P(200, "text/html", index_html, [=](const String &var){
      return this->processor(var);
    });
  });
  this->server.on("/", HTTP_POST, [=](AsyncWebServerRequest *request) {
    int baudrate = this->baud_rate;
    int params_amount = request->params();
    for(auto &p : Commands)
    {
      p.second._zero_x = false;
      p.second._zero_y = false;
      p.second._zero_z = false;
    }
    this->enable_wifi = request->hasParam(PARAM_INPUT_enable_wifi, true);
    this->enable_bt = request->hasParam(PARAM_INPUT_enable_bt, true);
    this->wifi_sleep = request->hasParam(PARAM_INPUT_wifi_sleep, true);
    this->pause_wifi_with_bt = request->hasParam(PARAM_INPUT_pause_wifi, true);
    this->cancel_jog_on_change = request->hasParam(PARAM_INPUT_cancel_jog, true);
    Wheel::cancel_jog_on_change = this->cancel_jog_on_change;     // takes effect at once, no restart needed
    this->accept_status = request->hasParam(PARAM_INPUT_accept_status, true);
    Wheel::accept_status = this->accept_status;                     // takes effect at once
    this->suppress_logging = request->hasParam(PARAM_INPUT_suppress_logging, true);
    this->suppress_status = request->hasParam(PARAM_INPUT_suppress_status, true);
    HostLink::instance().set_suppress_logs(this->suppress_logging);       // also at once
    HostLink::instance().set_suppress_status(this->suppress_status);
    for (int i = 0; i < params_amount; i++)
    {
      const AsyncWebParameter *p = request->getParam(i);
      if (strcmp(p->name().c_str(), PARAM_INPUT_ssid) == 0) this->ssid = String(p->value());
      else if (strcmp(p->name().c_str(), PARAM_INPUT_psw) == 0) this->password = String(p->value());  
      else if (strcmp(p->name().c_str(), PARAM_INPUT_hostname) == 0) this->hostname = String(p->value());
      else if (strcmp(p->name().c_str(), PARAM_INPUT_bt_device_name) == 0) this->bt_device_name = String(p->value());
      else if (strcmp(p->name().c_str(), PARAM_INPUT_baudrate) == 0) this->baud_rate = (uint32_t)strtol((p->value()).c_str(), NULL, 10);
      else if (strcmp(p->name().c_str(), PARAM_INPUT_wifi_pause_after) == 0) this->wifi_pause_after_s = clamp_seconds(strtol(p->value().c_str(), NULL, 10), 1, 3600);
      else if (strcmp(p->name().c_str(), PARAM_INPUT_wifi_resume_after) == 0) this->wifi_resume_after_s = clamp_seconds(strtol(p->value().c_str(), NULL, 10), 1, 3600);
      else if (strcmp(p->name().c_str(), PARAM_INPUT_wifi_time_wait) == 0) this->wifi_time_wait_s = clamp_seconds(strtol(p->value().c_str(), NULL, 10), 0, 600);
      else
      {
        int idx; bool is_name, is_alt, zx, zy, zz;
        if(parse_command_field(p->name().c_str(), idx, is_name, is_alt, zx, zy, zz))
        {
          // we have a match to a command attribute. 
          if(!is_name && !is_alt && !zx && !zy && !zz) Commands[idx]._command_on = Command_t::unescape_ctrl_characters(p->value());
          if(!is_name && is_alt) Commands[idx]._command_off = Command_t::unescape_ctrl_characters(p->value());
          if(is_name && !is_alt) Commands[idx]._name_on = p->value();
          if(is_name && is_alt) Commands[idx]._name_off = p->value();
          Commands[idx]._zero_x |= zx;  
          Commands[idx]._zero_y |= zy;  
          Commands[idx]._zero_z |= zz; 
        }
      }
    }
    Command_t::merge(&Wheel::Commands, &this->Commands, true);
    if(WiFi.isConnected()) this->ApplyWifiSleep();       // takes effect at once
    this->write_values_to_eeprom();
    this->Print();
    // Answer a save with a redirect to the page (Post/Redirect/Get). Showing the page as the answer to the POST left 
    // the browser with a form post as its current page: a reload, which is all an installed app has, asked to send the 
    // form again.
    AsyncWebServerResponse *response = request->beginResponse(303);
    response->addHeader("Location", "/?saved=1");
    request->send(response);
    if(this->baud_rate != baudrate) ESP.restart();
  });
  this->server.on("/favicon.ico", HTTP_GET, [](AsyncWebServerRequest *request){
    request->send(200, "image/x-icon", favicon_ico, favicon_ico_len);
  });
  // Files that make the page installable as an app. They are served as raw bytes, without the template processor.
  // The reverse proxy in front of the wheel terminates HTTPS; everything else lives here, on the wheel.
  struct PwaFile { const char* path; const char* type; const uint8_t* data; size_t len; bool no_cache; };
  static const PwaFile pwa_files[] = {
    { "/sw.js",                    "text/javascript",           pwa_sw_js,        pwa_sw_js_len,        true  },
    { "/offline.html",             "text/html",                 pwa_offline_html, pwa_offline_html_len, false },
    { "/manifest.webmanifest",     "application/manifest+json", pwa_manifest,     pwa_manifest_len,     true  },
    { "/icons/icon-192x192.png",   "image/png",                 pwa_icon_192,     pwa_icon_192_len,     false },
    { "/icons/icon-512x512.png",   "image/png",                 pwa_icon_512,     pwa_icon_512_len,     false },
    { "/icons/apple-touch-icon.png","image/png",                pwa_icon_apple,   pwa_icon_apple_len,   false },
    { "/icons/favicon.svg",        "image/svg+xml",             pwa_favicon_svg,  pwa_favicon_svg_len,  false },
  };
  for (const PwaFile& f : pwa_files) {
    this->server.on(f.path, HTTP_GET, [&f](AsyncWebServerRequest *request){
      AsyncWebServerResponse *response = request->beginResponse_P(200, f.type, f.data, f.len);
      // sw.js and the manifest must always be revalidated so that updates are noticed.
      response->addHeader("Cache-Control", f.no_cache ? "no-cache" : "public, max-age=86400");
      request->send(response);
    });
  }
  server.begin();
}

/**
 * @brief Applies wifi_sleep to the WiFi station: modem sleep on or off. Call it after the station was started.
 */
void Config::ApplyWifiSleep()
{
  WiFi.setSleep(this->wifi_sleep);
}

/**
 * @brief Stops the access point at the ESP. 
 */
void Config::StopAP()
{
  if(this->wifi_ap_on)
  {
    this->server.end();
    WiFi.softAPdisconnect();
    this->wifi_ap_on = false;
    Logger.Info_f(F("Wifi Access Point shutdown..."));
  }
}
#pragma endregion

#pragma region protected methods
/**
 * @brief Reads the configuration from EEPROM
 * @param print - true to print the value, false otherwise
 * 
 */
void Config::get_config(bool print)
{  
  this->read_values_from_eeprom(print);
  this->has_config = true;
  if(print) this->Print();
}
#pragma endregion

#pragma region private methods
/**
 * @brief Implements the 404 Handler for the web server
 * 
 * @param request - The request
 */
void Config::not_found(AsyncWebServerRequest *request)
{
  request->send(404, "text/plain", "Not found");
}

/**
 * @brief Returns the actual values corresponding to various tokens in the page. 
 * 
 * @param var - the token to replace
 * @return String - the value for the token.
 */
String Config::processor(const String &var)
{
  if (var == "SUCCESSFULLY_CONNECTED" && this->wifi_connected == true) return F("<p class=\"notice ok\">Successfully connected to WiFi!</p>");
  if (var == "SUCCESSFULLY_CONNECTED" && this->wifi_connected == false) return F("<p class=\"notice error\">Not connected to WiFi!</p>");
  if (var == "PLEASE_RESTART" && this->values_saved == true) return F("<p class=\"notice\">Settings saved! Please restart the controller.</p>");
  if (var == "PLEASE_RESTART" && this->values_saved == false) return F("");
  if (var == "SSID") return this->ssid;
  if (var == "PWD") return this->password;
  if (var == "BAUDRATE") return String(this->baud_rate);
  if (var == "BT_DEVICE_NAME") return this->bt_device_name;
  if (var == "HOSTNAME") return this->hostname;  
  if (var == "ENABLE_WIFI") return this->enable_wifi ? F("checked") : F("");
  if (var == "ENABLE_BT") return this->enable_bt ? F("checked") : F("");
  if (var == "WIFI_SLEEP") return this->wifi_sleep ? F("checked") : F("");
  if (var == "PAUSE_WIFI_WITH_BT") return this->pause_wifi_with_bt ? F("checked") : F("");
  if (var == "WIFI_PAUSE_AFTER") return String(this->wifi_pause_after_s);
  if (var == "WIFI_RESUME_AFTER") return String(this->wifi_resume_after_s);
  if (var == "WIFI_TIME_WAIT") return String(this->wifi_time_wait_s);
  if (var == "CANCEL_JOG") return this->cancel_jog_on_change ? F("checked") : F("");
  if (var == "ACCEPT_STATUS") return this->accept_status ? F("checked") : F("");
  if (var == "SUPPRESS_LOGGING") return this->suppress_logging ? F("checked") : F("");
  if (var == "SUPPRESS_STATUS") return this->suppress_status ? F("checked") : F("");
  int idx; bool is_name, is_alt, zx, zy, zz;
  if (parse_command_field(var.c_str(), idx, is_name, is_alt, zx, zy, zz))
  { 
    if(!is_name && !is_alt && !zx && !zy && !zz) return Command_t::escape_ctrl_characters(Commands[idx]._command_on);
    if(!is_name && is_alt) return Command_t::escape_ctrl_characters(Commands[idx]._command_off);
    if(is_name && !is_alt) return Commands[idx]._name_on;
    if(is_name && is_alt) return Commands[idx]._name_off;
    if(zx) return Commands[idx]._zero_x ? F("checked") : F("");
    if(zy) return Commands[idx]._zero_y ? F("checked") : F("");
    if(zz) return Commands[idx]._zero_z ? F("checked") : F("");
  }
  Logger.Info_f(F("Unknonw token: %s"), var.c_str());
  return String();
}

/**
 * @brief Reads string from EEPROM
 * 
 * @param addrOffset - offset at which to read. 
 * @param pos - pointer to interger holding the position of the next value after read.
 * @return String
 */
String Config::read_string_from_eeprom(int addrOffset, int *pos)
{
  int i = 0;
  byte b2 = EEPROM.read(addrOffset++);
  byte b1 = EEPROM.read(addrOffset++);
  uint16_t len = 0;
  len |= b2;
  len <<= 8;
  len |= b1;
 
  if(len == 65535) len = 0;
    // EEPROM might be initialized with 0xF instead of 0x0. 
    // this will help in those cases. 

  char data[len + 1];
  for (i = 0; i < len; i++) data[i] = EEPROM.read(addrOffset + i);
  data[i] = '\0';
  *pos = addrOffset + i;

  return String(data);
}

/**
 * @brief Reads configuration values from EEPROM
 * 
 * @param print -determines if to print messages. Set to false to supress messaging.
 */
void Config::read_values_from_eeprom(bool print)
{
  // the first two eeprom bytes simply contain the string OK. That is to indicate that the eeprom partition has been written at least once. 
  // this is followed by a byte containin the length of the serialized JSON config string followed by hte string itself.  
  int pos = 0;
  if(EEPROM.begin(EEPROM_SIZE))
  {
    if(print) Logger.Info(F("EEPROM initialized."));
  }
  else 
  {
    Logger.Error(F("Critital - Unable to initialize EEPROM."));
    return;
  }
  if(read_string_from_eeprom(pos, &pos) == "OK")
  {
    if(print)Logger.Info(F("Found valid EEPROM block"));
    String s = read_string_from_eeprom(pos, &pos);
    DynamicJsonDocument d = DynamicJsonDocument(EEPROM_SIZE);
    deserializeJson(d, s);
    this->enable_wifi = d["enable_wifi"]; 
    this->enable_bt = d["enable_bt"];
    this->wifi_sleep = d["wifi_sleep"] | true;                // the next five are absent in configurations saved by older firmware
    this->pause_wifi_with_bt = d["pause_wifi_with_bt"] | true;
    this->wifi_pause_after_s = clamp_seconds(d["wifi_pause_after_s"] | 10, 1, 3600);
    this->wifi_resume_after_s = clamp_seconds(d["wifi_resume_after_s"] | 30, 1, 3600);
    this->wifi_time_wait_s = clamp_seconds(d["wifi_time_wait_s"] | 60, 0, 600);
    this->hostname = String(d["hostname"].as<String>());
    this->bt_device_name = String(d["bt_device_name"].as<String>());
    this->ssid = String(d["ssid"].as<String>());
    this->password = String(d["pwd"].as<String>());
    this->baud_rate = d["speed"];
    this->cancel_jog_on_change = d["cancel_jog"] | false;     // absent in configurations saved by older firmware
    Wheel::cancel_jog_on_change = this->cancel_jog_on_change;
    this->accept_status = d["accept_status"] | true;          // absent in configurations saved by older firmware
    Wheel::accept_status = this->accept_status;
    this->suppress_logging = d["suppress_logging"] | false;   // absent in configurations saved by older firmware
    this->suppress_status = d["suppress_status"] | false;
    int idx=0;
    for (JsonObject command : d["commands"].as<JsonArray>()) 
    {
      this->Commands[idx]._command_on = String(command["c"].as<String>());
      this->Commands[idx]._name_on = String(command["cn"].as<String>());
      this->Commands[idx]._command_off = String(command["ca"].as<String>());
      this->Commands[idx]._name_off = String(command["cna"].as<String>());
      this->Commands[idx]._zero_x = command["zX"].as<bool>();
      this->Commands[idx]._zero_y = command["zY"].as<bool>();
      this->Commands[idx]._zero_z = command["zZ"].as<bool>();
      idx++;
    }
    Command_t::merge(&this->Commands, &Wheel::Commands);
    Command_t::merge(&Wheel::Commands, &this->Commands, true);
  }
  EEPROM.end();
}

/**
 * @brief Writes a string to EEPROM
 * 
 * @param addrOffset - offset at which to write
 * @param str_to_write - string to write
 * @return int the position in the Flash where the next object can be written
 */
int Config::write_string_to_eeprom(int addrOffset, const String &str_to_write)
{
  int i = 0;
  uint16_t len = str_to_write.length();
  byte b1 = len & 0x000000ff;
  byte b2 = (len & 0x0000ff00) >> 8;
  EEPROM.write(addrOffset++, b2);
  EEPROM.write(addrOffset++, b1);
  if (len > 0)
  {
    for (i = 0; i < len; i++)
    {
      EEPROM.write(addrOffset + i, str_to_write[i]);
    }
  }
  return addrOffset + i;
}

/**
 * @brief Write configuration values to EEPROM
 * 
 */
void Config::write_values_to_eeprom()
{
  // the first two eeprom bytes simply contain the string OK. That is to indicate that the eeprom partition has been written at least once. 
  // this is followed by a byte containin the length of the serialized JSON config string followed by hte string itself.   
  if(EEPROM.begin(EEPROM_SIZE)) Logger.Info(F("EEPROM initialized."));
  else 
  {
    Logger.Error(F("Critital - Unable to initialize EEPROM."));
    return;
  }
  int pos = write_string_to_eeprom(0, "OK");

  DynamicJsonDocument config = DynamicJsonDocument(EEPROM_SIZE);
  config["enable_wifi"] = this->enable_wifi;
  config["enable_bt"] = this->enable_bt;
  config["wifi_sleep"] = this->wifi_sleep;
  config["pause_wifi_with_bt"] = this->pause_wifi_with_bt;
  config["wifi_pause_after_s"] = this->wifi_pause_after_s;
  config["wifi_resume_after_s"] = this->wifi_resume_after_s;
  config["wifi_time_wait_s"] = this->wifi_time_wait_s;
  config["hostname"] = this->hostname;
  config["bt_device_name"] = this->bt_device_name;
  config["ssid"] = this->ssid;
  config["pwd"] = this->password;
  config["speed"] = this->baud_rate;
  config["cancel_jog"] = this->cancel_jog_on_change;
  config["accept_status"] = this->accept_status;
  config["suppress_logging"] = this->suppress_logging;
  config["suppress_status"] = this->suppress_status;
  JsonArray commands = config["commands"].to<JsonArray>();
  for(int i=0; i<12; i++)
  {
    JsonObject command = commands.createNestedObject();
    command["c"] = this->Commands[i]._command_on;
    command["cn"] = this->Commands[i]._name_on;
    command["ca"] = this->Commands[i]._command_off;
    command["cna"] = this->Commands[i]._name_off;
    command["zX"] = this->Commands[i]._zero_x;
    command["zY"] = this->Commands[i]._zero_y;
    command["zZ"] = this->Commands[i]._zero_z;
  }
  int size = measureJson(config) + 1;
  char *buf = (char *)heap_caps_malloc(size*sizeof(char), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  serializeJson(config, buf, size);
  pos = write_string_to_eeprom(pos, buf);
  free(buf);

  if(!EEPROM.commit()) Logger.Error(F("Critical - Unable to commit EEPROM changes."));
  EEPROM.end();

  Logger.Info(F("New value saved in flash memory"));
  values_saved = true;  
}
#pragma endregion
