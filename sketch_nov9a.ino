#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <Preferences.h>
#include "secrets.h"  // WiFi credentials (git-ignored, see secrets.h.example)

// ---- WiFi ----
const char* WIFI_SSID = WIFI_SSID_VALUE;
const char* WIFI_PASS = WIFI_PASS_VALUE;
const char* HOSTNAME = "fan";  // reachable at http://fan.local

const int adcPin = 33;  // ADC1 pin
const int fanPin = 17;

// Divider: 3.3V -- SERIES_R -- (adcPin) -- NTC -- GND
const float SERIES_R = 10000.0;    // fixed resistor (ohms)
const float NTC_R25 = 10000.0;     // thermistor resistance at 25 C
const float NTC_B = 3950.0;        // B coefficient (check your datasheet)
const float VCC_MV = 3300.0;

// Defaults; the dashboard sliders change these and they are saved to flash
float tempOn = 25.0;   // fan on above this (C)
float tempOff = 23.0;  // fan off below this (C), avoids rapid toggling
const float MIN_GAP = 1.0;  // tempOn must exceed tempOff by at least this

const int SAMPLES = 16;

// History: one point every HIST_INTERVAL_MS, newest last (30 min)
const int HIST_LEN = 180;
const unsigned long HIST_INTERVAL_MS = 10000;
float hist[HIST_LEN];
int histCount = 0;
int histHead = 0;  // next write index

WebServer server(80);
Preferences prefs;

bool fanOn = false;
float tempC = NAN;
float maxC = NAN;
float minC = NAN;
unsigned long fanOnSince = 0;
unsigned long fanTotalMs = 0;
unsigned long lastSense = 0;
unsigned long lastHist = 0;

const char PAGE[] PROGMEM = R"rawliteral(<!doctype html>
<html lang="en"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Router Cooler</title>
<style>
:root{--bg:#0e1116;--card:#171b23;--line:#262c38;--text:#e8ecf3;--mute:#8a93a6;--cool:#38bdf8;--warm:#fb923c;--hot:#f43f5e;--ok:#34d399}
@media (prefers-color-scheme:light){:root{--bg:#f3f5f9;--card:#fff;--line:#e2e6ee;--text:#151a24;--mute:#667085}}
*{box-sizing:border-box}
body{margin:0;background:var(--bg);color:var(--text);font:16px/1.4 system-ui,-apple-system,Segoe UI,Roboto,sans-serif}
main{max-width:760px;margin:0 auto;padding:24px 16px 40px}
header{display:flex;justify-content:space-between;align-items:center;margin-bottom:20px}
h1{font-size:18px;margin:0;font-weight:600}
.dot{display:inline-block;width:9px;height:9px;border-radius:50%;background:var(--ok);margin-right:8px}
.dot.off{background:var(--hot)}
.conn{color:var(--mute);font-size:13px}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:14px}
@media(max-width:560px){.grid{grid-template-columns:1fr}}
.card{background:var(--card);border:1px solid var(--line);border-radius:16px;padding:20px}
.label{color:var(--mute);font-size:12px;text-transform:uppercase;letter-spacing:.08em}
.temp{font-size:64px;font-weight:700;line-height:1.1;margin:6px 0 2px;font-variant-numeric:tabular-nums}
.temp small{font-size:26px;color:var(--mute);font-weight:500}
.bar{height:8px;background:var(--line);border-radius:99px;margin-top:16px;position:relative;overflow:hidden}
.bar i{position:absolute;left:0;top:0;bottom:0;border-radius:99px;transition:width .6s,background .6s}
.fan{display:flex;align-items:center;gap:16px;margin-top:8px}
.fan svg{width:64px;height:64px;color:var(--mute)}
.fan.on svg{color:var(--cool);animation:spin 0.8s linear infinite}
@keyframes spin{to{transform:rotate(360deg)}}
.state{font-size:34px;font-weight:700}
.sub{color:var(--mute);font-size:14px}
.full{grid-column:1/-1}
.stats{display:grid;grid-template-columns:repeat(4,1fr);gap:12px;margin-top:4px}
@media(max-width:560px){.stats{grid-template-columns:repeat(2,1fr)}}
.stats b{display:block;font-size:20px;font-variant-numeric:tabular-nums}
.sl{margin-top:14px}
.sl .row{display:flex;justify-content:space-between;align-items:baseline}
.sl b{font-size:20px;font-variant-numeric:tabular-nums}
input[type=range]{width:100%;margin:10px 0 0;accent-color:var(--cool);height:28px}
#sOn{accent-color:var(--hot)}
#chart{width:100%;height:180px;display:block;margin-top:10px}
</style></head><body><main>
<header><h1>Router Cooler</h1><span class="conn"><span id="dot" class="dot"></span><span id="conn">connecting…</span></span></header>
<div class="grid">
  <div class="card">
    <div class="label">Temperature</div>
    <div class="temp"><span id="t">--</span><small> °C</small></div>
    <div class="sub" id="band">&nbsp;</div>
    <div class="bar"><i id="bar"></i></div>
  </div>
  <div class="card">
    <div class="label">Fan</div>
    <div class="fan" id="fan">
      <svg viewBox="0 0 24 24" fill="currentColor"><circle cx="12" cy="12" r="2"/><path d="M12 3c3 0 4.500 2.400 3.600 4.600-.5 1.100-1.600 1.800-2.800 1.800L12 9.200z"/><path d="M21 12c0 3-2.400 4.500-4.600 3.600-1.100-.5-1.800-1.600-1.800-2.800l.2-.8z"/><path d="M12 21c-3 0-4.500-2.400-3.600-4.600.5-1.100 1.600-1.800 2.800-1.800l.8.2z"/><path d="M3 12c0-3 2.400-4.500 4.600-3.600 1.100.5 1.800 1.600 1.800 2.800l-.2.800z"/></svg>
    <div><div class="state" id="state">--</div><div class="sub" id="fansub">&nbsp;</div></div>
    </div>
  </div>
  <div class="card full">
    <div class="label">Last 30 minutes</div>
    <svg id="chart" viewBox="0 0 700 180" preserveAspectRatio="none"></svg>
  </div>
  <div class="card full">
    <div class="label">Fan settings</div>
    <div class="sl"><div class="row"><span>Turn on above</span><b id="vOn">--</b></div>
      <input type="range" id="sOn" min="20" max="40" step="0.5" disabled></div>
    <div class="sl"><div class="row"><span>Turn off below</span><b id="vOff">--</b></div>
      <input type="range" id="sOff" min="15" max="39" step="0.5" disabled></div>
    <div class="sub" id="saved" style="margin-top:10px">&nbsp;</div>
  </div>
  <div class="card full">
    <div class="stats">
      <div><span class="label">Min / Max</span><b id="mm">--</b></div>
      <div><span class="label">Fan runtime</span><b id="rt">--</b></div>
      <div><span class="label">WiFi</span><b id="wifi">--</b></div>
      <div><span class="label">Uptime</span><b id="up">--</b></div>
    </div>
  </div>
</div>
</main>
<script>
const $=id=>document.getElementById(id);
const fmt=s=>{s=Math.floor(s);const d=Math.floor(s/86400),h=Math.floor(s%86400/3600),m=Math.floor(s%3600/60);return d?d+"d "+h+"h":h?h+"h "+m+"m":m+"m "+(s%60)+"s"};
function color(t,on,off){return t>=on?"var(--hot)":t>off?"var(--warm)":"var(--cool)"}
function chart(h,on,off){
  const svg=$("chart");if(h.length<2){svg.innerHTML="";return}
  const W=700,H=180,p=6;
  let lo=Math.min(...h,off)-1,hi=Math.max(...h,on)+1;
  const x=i=>p+(W-2*p)*i/(h.length-1), y=v=>H-p-(H-2*p)*(v-lo)/(hi-lo);
  const pts=h.map((v,i)=>x(i).toFixed(1)+","+y(v).toFixed(1));
  const line="M"+pts.join(" L");
  const area=line+" L"+x(h.length-1).toFixed(1)+","+H+" L"+x(0)+","+H+" Z";
  const c=color(h[h.length-1],on,off);
  svg.innerHTML=
   `<defs><linearGradient id="g" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="${c}" stop-opacity=".35"/><stop offset="1" stop-color="${c}" stop-opacity="0"/></linearGradient></defs>`+
   `<line x1="0" x2="${W}" y1="${y(on)}" y2="${y(on)}" stroke="var(--hot)" stroke-dasharray="4 5" opacity=".6"/>`+
   `<line x1="0" x2="${W}" y1="${y(off)}" y2="${y(off)}" stroke="var(--cool)" stroke-dasharray="4 5" opacity=".6"/>`+
   `<path d="${area}" fill="url(#g)"/><path d="${line}" fill="none" stroke="${c}" stroke-width="2.5" stroke-linejoin="round" vector-effect="non-scaling-stroke"/>`;
}
const GAP=1;let dragging=false,saveT=null;
function showSl(){$("vOn").textContent=(+$("sOn").value).toFixed(1)+" °C";$("vOff").textContent=(+$("sOff").value).toFixed(1)+" °C"}
function syncSliders(on,off){
  if(dragging||saveT)return;
  $("sOn").disabled=$("sOff").disabled=false;
  $("sOn").value=on;$("sOff").value=off;showSl();
}
function onSlide(which){
  dragging=true;
  const on=$("sOn"),off=$("sOff");
  if(which==="on"&&+on.value-GAP<+off.value)off.value=+on.value-GAP;
  if(which==="off"&&+off.value+GAP>+on.value)on.value=+off.value+GAP;
  showSl();$("saved").textContent="Unsaved…";
  clearTimeout(saveT);
  saveT=setTimeout(save,500);
}
async function save(){
  const body="on="+$("sOn").value+"&off="+$("sOff").value;
  try{
    const r=await fetch("/api/set",{method:"POST",headers:{"Content-Type":"application/x-www-form-urlencoded"},body});
    if(!r.ok)throw 0;
    $("saved").textContent="Saved";setTimeout(()=>{if($("saved").textContent==="Saved")$("saved").innerHTML="&nbsp;"},2000);
  }catch(e){$("saved").textContent="Could not save"}
  saveT=null;dragging=false;
}
$("sOn").addEventListener("input",()=>onSlide("on"));
$("sOff").addEventListener("input",()=>onSlide("off"));
async function tick(){
  try{
    const r=await fetch("/api/status",{cache:"no-store"});const s=await r.json();
    $("dot").className="dot";$("conn").textContent="live";
    if(s.temp===null){$("t").textContent="--";$("state").textContent="Sensor error";return}
    $("t").textContent=s.temp.toFixed(1);
    const c=color(s.temp,s.on,s.off);
    $("bar").style.width=Math.max(4,Math.min(100,(s.temp-15)/(40-15)*100))+"%";$("bar").style.background=c;
    $("band").textContent=s.temp>=s.on?"Hot, cooling":s.temp>s.off?"Warm":"Cool";
    $("fan").className="fan"+(s.fan?" on":"");
    $("state").textContent=s.fan?"ON":"OFF";
    $("fansub").textContent=s.fan?"Running "+fmt(s.fanSince):"Idle";
    syncSliders(s.on,s.off);
    $("mm").textContent=s.min.toFixed(1)+" / "+s.max.toFixed(1);
    $("rt").textContent=fmt(s.fanTotal);
    $("wifi").textContent=s.rssi+" dBm";$("up").textContent=fmt(s.uptime);
    chart(s.hist,s.on,s.off);
  }catch(e){$("dot").className="dot off";$("conn").textContent="offline"}
}
tick();setInterval(tick,2000);
</script></body></html>)rawliteral";

float readTempC() {
  long mvSum = 0;
  for (int i = 0; i < SAMPLES; i++) {
    mvSum += analogReadMilliVolts(adcPin);
    delay(2);
  }
  float mv = mvSum / (float)SAMPLES;
  if (mv < 1.0 || mv >= VCC_MV - 1.0) return NAN;  // sensor open/shorted

  float rNtc = SERIES_R * mv / (VCC_MV - mv);
  float invT = 1.0 / 298.15 + log(rNtc / NTC_R25) / NTC_B;
  return 1.0 / invT - 273.15;
}

void addHistory(float v) {
  hist[histHead] = v;
  histHead = (histHead + 1) % HIST_LEN;
  if (histCount < HIST_LEN) histCount++;
}

void handleStatus() {
  String j;
  j.reserve(2048);
  j += "{\"temp\":";
  j += isnan(tempC) ? String("null") : String(tempC, 1);
  j += ",\"fan\":";
  j += fanOn ? "true" : "false";
  j += ",\"on\":" + String(tempOn, 1);
  j += ",\"off\":" + String(tempOff, 1);
  j += ",\"min\":" + String(isnan(minC) ? 0 : minC, 1);
  j += ",\"max\":" + String(isnan(maxC) ? 0 : maxC, 1);
  j += ",\"rssi\":" + String(WiFi.RSSI());
  j += ",\"uptime\":" + String(millis() / 1000);
  unsigned long total = fanTotalMs + (fanOn ? millis() - fanOnSince : 0);
  j += ",\"fanTotal\":" + String(total / 1000);
  j += ",\"fanSince\":" + String(fanOn ? (millis() - fanOnSince) / 1000 : 0);
  j += ",\"hist\":[";
  for (int i = 0; i < histCount; i++) {
    int idx = (histHead - histCount + i + HIST_LEN) % HIST_LEN;
    if (i) j += ",";
    j += String(hist[idx], 1);
  }
  j += "]}";
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", j);
}

void handleSet() {
  if (!server.hasArg("on") || !server.hasArg("off")) {
    server.send(400, "text/plain", "need on and off");
    return;
  }
  float on = constrain(server.arg("on").toFloat(), 16.0f, 45.0f);
  float off = constrain(server.arg("off").toFloat(), 15.0f, 44.0f);
  if (off > on - MIN_GAP) off = on - MIN_GAP;
  tempOn = on;
  tempOff = off;
  prefs.putFloat("on", tempOn);
  prefs.putFloat("off", tempOff);
  Serial.printf("Thresholds set: on %.1f, off %.1f\n", tempOn, tempOff);
  handleStatus();
}

void handleRoot() {
  server.send_P(200, "text/html", PAGE);
}

void connectWifi() {
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(HOSTNAME);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Connecting to WiFi");
  unsigned long start = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - start < 20000) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("Dashboard: http://");
    Serial.print(WiFi.localIP());
    Serial.println("  (or http://fan.local)");
    MDNS.begin(HOSTNAME);
  } else {
    Serial.println("WiFi failed, fan control still works");
  }
}

void setup() {
  pinMode(fanPin, OUTPUT);
  digitalWrite(fanPin, LOW);
  Serial.begin(115200);
  analogReadResolution(12);

  prefs.begin("fan", false);
  tempOn = prefs.getFloat("on", tempOn);
  tempOff = prefs.getFloat("off", tempOff);

  connectWifi();
  server.on("/", handleRoot);
  server.on("/api/status", handleStatus);
  server.on("/api/set", HTTP_POST, handleSet);
  server.begin();
}

void loop() {
  server.handleClient();

  unsigned long now = millis();
  if (now - lastSense >= 1000 || lastSense == 0) {
    lastSense = now;
    tempC = readTempC();

    if (isnan(tempC)) {
      Serial.println("Sensor error");
    } else {
      if (!fanOn && tempC > tempOn) {
        fanOn = true;
        fanOnSince = now;
      } else if (fanOn && tempC < tempOff) {
        fanOn = false;
        fanTotalMs += now - fanOnSince;
      }
      digitalWrite(fanPin, fanOn ? HIGH : LOW);

      if (isnan(maxC) || tempC > maxC) maxC = tempC;
      if (isnan(minC) || tempC < minC) minC = tempC;

      Serial.print("Temp: ");
      Serial.print(tempC, 1);
      Serial.print(" C | Fan: ");
      Serial.println(fanOn ? "ON" : "OFF");
    }
  }

  if (!isnan(tempC) && (lastHist == 0 || now - lastHist >= HIST_INTERVAL_MS)) {
    lastHist = now;
    addHistory(tempC);
  }

  // Retry WiFi in the background if it dropped
  static unsigned long lastWifiCheck = 0;
  if (now - lastWifiCheck > 15000) {
    lastWifiCheck = now;
    if (WiFi.status() != WL_CONNECTED) WiFi.reconnect();
  }
}
