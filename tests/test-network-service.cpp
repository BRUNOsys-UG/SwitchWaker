#include <cassert>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <string>
#include <map>
#include <vector>
#include <algorithm>
// Compile the actual network module using host-side doubles for device APIs.
class String {
  std::string s;
public:
  String()=default; String(const char* x):s(x){} String(std::string x):s(std::move(x)){}
  const char *c_str()const{return s.c_str();} size_t length()const{return s.size();} bool isEmpty()const{return s.empty();}
  void replace(const char* a,const char*b){size_t p=0;while((p=s.find(a,p))!=std::string::npos){s.replace(p,std::strlen(a),b);p+=std::strlen(b);}}
  friend String operator+(const String&a,const String&b){return String(a.s+b.s);} String&operator+=(const String&b){s+=b.s;return *this;}
  friend bool operator!=(const String&a,const String&b){return a.s!=b.s;} friend bool operator==(const String&a,const String&b){return a.s==b.s;}
};
uint32_t t=0; uint32_t millis(){return t;}
constexpr int WIFI_AP=1,WIFI_STA=2,WIFI_MODE_NULL=0,WL_CONNECTED=3;
struct IP {const char* text;String toString(){return text;}};
struct Wifi {int current=0,status_code=0;bool ap=false,persist=true;std::string name,ssid;
  void persistent(bool x){persist=x;} bool mode(int x){current=x;if(x!=WIFI_AP)ap=false;if(x!=WIFI_STA)status_code=0;return true;}
  bool softAP(const char*,const char*){assert(current==WIFI_AP);ap=true;return true;} bool softAPdisconnect(bool){ap=false;return true;}
  IP softAPIP(){return {"192.168.4.1"};} IP localIP(){return {"192.168.1.50"};} int status(){return status_code;}
  bool setHostname(const char*x){assert(current==WIFI_MODE_NULL);name=x;return true;} void setAutoReconnect(bool){}
  int begin(const char*x,const char*){assert(current==WIFI_STA&&!ap);ssid=x;return 0;}
} WiFi;
struct DNS {bool active=false;void stop(){active=false;} void start(int,const char*,IP){assert(WiFi.ap);active=true;}}g_dns;
bool g_ap_mode=false,g_hid_ready=true,g_host_valid=true,g_boot_check_pending=false,reset=false,busy=false;
const char*kApSsid="SwitchWaker",*kApPassword="switchhome";
struct Log {template<class...T>void printf(const char*,T...){}void println(const char*){}} Serial;
struct Prefs {std::vector<uint8_t> buf;size_t getBytesLength(const char*){return buf.size();}size_t getBytes(const char*,void*p,size_t n){if(n!=buf.size())return 0;memcpy(p,buf.data(),n);return n;} size_t putBytes(const char*,const void*p,size_t n){auto*b=static_cast<const uint8_t*>(p);buf.assign(b,b+n);return n;}}g_prefs;
struct Server {std::map<std::string,String> args;int code=0;String response;bool hasArg(const char*k){return args.count(k);}String arg(const char*k){return args[k];}void send(int c,const char*,const String&s){code=c;response=s;}}g_server;
String numberField(const char*,const char*,uint32_t,uint32_t,uint32_t){return "number";}
bool readSetting(const char*,uint32_t,uint32_t,uint32_t&out){out=1883;return true;}
void redirectRoot(){g_server.code=303;}
bool resetPending(){return reset;}bool wakeBusy(){return busy;}
enum class ResetMode{None,Factory,Pairing}; ResetMode g_reset_mode=ResetMode::None;
int standbys=0;void startStandby(){++standbys;}
int wakes=0,homes=0,reconnects=0,parks=0;bool openRadio(){return true;}void startWake(bool){++wakes;}void armReconnect(bool){++reconnects;}bool queueHomePress(){++homes;return true;}void parkRadio(){++parks;}
struct Snapshot {bool connected=false,reporting_enabled=false;};Snapshot controllerSnapshot(){return {};}
const char*wakeStatus(){return "Idle";}
constexpr int ESP_BT_NON_CONNECTABLE=0,ESP_BT_NON_DISCOVERABLE=0,ESP_MAC_BT=0;
int dev;int*g_hid_dev=&dev;bool esp_hidd_dev_connected(int*){return false;}int esp_bt_gap_set_scan_mode(int,int){return 0;}int esp_bt_hid_device_disconnect(){return 0;}
int esp_read_mac(uint8_t*p,int){for(int i=0;i<6;i++)p[i]=static_cast<uint8_t>(i+1);return 0;}
#include "../portal_ui.h"
int restarts=0;void restartForNetwork(){++restarts;}
#include "../network_service.h"
void advance(uint32_t ms){t+=ms;serviceNetwork();}
void reboot(){assert(g_network_reboot&&g_apply_network);g_apply_network=false;g_network_reboot=false;g_network=NetworkConfig{};g_network_pending=NetworkConfig{};startWifi();}
void form(const char*mode,bool mqtt,bool discovery){g_server.args={{"mode",mode},{"ssid","home"},{"hostname","switchwaker"},{"broker","broker.local"},{"username","client"},{"wifi_password","12345678"},{"mqtt_password","secret"}};if(mqtt)g_server.args["mqtt"]="on";if(discovery)g_server.args["discovery"]="on";g_server.args["_ui"]="1";handleNetworkSettings();assert(g_server.code==200);assert(std::string(g_server.response.c_str()).find(g_network_reboot?"\"restart\":true":"\"restart\":false")!=std::string::npos);}
void event(int id,const char*topic="",const char*data="",bool retained=false,bool dup=false){esp_mqtt_event_t e{g_mqtt,topic,data,static_cast<int>(strlen(topic)),static_cast<int>(strlen(data)),static_cast<int>(strlen(data)),0,retained,dup};mqttEvent(nullptr,nullptr,id,&e);}
int main(){
  startWifi();assert(g_ap_mode&&WiFi.ap&&g_dns.active&&!client_started&&!WiFi.persist);
  assert(networkMode()==std::string("ap"));assert(networkIp()=="192.168.4.1");assert(std::string(networkStatusJson().c_str()).find("mqttEnabled\":false")!=std::string::npos);form("sta",false,false);advance(1199);assert(restarts==0&&WiFi.ap);advance(1);assert(restarts==1);reboot();assert(WiFi.current==WIFI_STA&&!WiFi.ap&&!g_dns.active&&!g_ap_mode&&!client_started);
  advance(30000);assert(g_ap_mode&&g_dns.active&&g_network_fallback&&g_network.sta);
  form("sta",true,true);advance(1200);assert(restarts==2);reboot();WiFi.status_code=WL_CONNECTED;advance(5000);assert(MDNS.active&&client_started&&!g_dns.active);
  event(MQTT_EVENT_CONNECTED);advance(5);assert(g_mqtt_online.load()&&subscriptions.size()==2);assert(publications.size()>=6);assert(std::any_of(publications.begin(),publications.end(),[](const auto&p){return p.topic.find("_standby/config")!=std::string::npos&&p.payload.find("\"payload_press\":\"standby\"")!=std::string::npos&&p.retain;}));
  assert(std::any_of(publications.begin(),publications.end(),[](const auto&p){return p.topic.find("_wake/config")!=std::string::npos&&p.payload.find("\"name\":\"Unlock\"")!=std::string::npos&&p.payload.find("\"payload_press\":\"wake\"")!=std::string::npos&&p.retain;}));
  const auto command=std::string(g_command_topic.c_str());event(MQTT_EVENT_DATA,command.c_str(),"wake",true);advance(5);assert(wakes==0);
  event(MQTT_EVENT_DATA,command.c_str(),"wake");advance(5);assert(wakes==1);event(MQTT_EVENT_DATA,command.c_str(),"home");advance(5);assert(homes==1&&reconnects==1);
  event(MQTT_EVENT_DATA,command.c_str(),"standby");advance(5);assert(standbys==1);
  busy=true;event(MQTT_EVENT_DATA,command.c_str(),"standby");advance(5);assert(standbys==1);event(MQTT_EVENT_DATA,command.c_str(),"disconnect");advance(5);assert(parks==0);busy=false;event(MQTT_EVENT_DATA,command.c_str(),"disconnect");advance(5);assert(parks==1);handleDisconnect();assert(parks==2&&g_server.code==303);
  form("sta",false,false);advance(1200);assert(restarts==2);assert(!client_started&&MDNS.active&&!g_dns.active);assert(std::any_of(publications.begin(),publications.end(),[](const auto&p){return p.topic.find("homeassistant/button/")==0&&p.payload.empty()&&p.retain;}));
  WiFi.status_code=0;advance(1);advance(30000);assert(g_ap_mode&&g_dns.active&&!MDNS.active);
  form("ap",true,true);advance(1200);assert(restarts==3);reboot();advance(5000);assert(g_ap_mode&&g_dns.active&&!client_started);
  assert(std::string(networkHtml().c_str()).find("secret")==std::string::npos);
  assert(std::string(networkHtml().c_str()).find("12345678")==std::string::npos);
  std::puts("PASS: actual network module with mocked device APIs: AP/STA exclusivity, delayed restart, saved settings reload, fallback, optional MQTT, discovery/removal, dispatch, password redaction");
  delete g_mqtt_queue;
}
