#pragma once
#include <cstdint>
#include <string>
#include <vector>
using esp_event_base_t=const char*;
using esp_err_t=int;
constexpr int ESP_OK=0, MQTT_TRANSPORT_OVER_TCP=1, MQTT_EVENT_ANY=-1, MQTT_EVENT_CONNECTED=1, MQTT_EVENT_DISCONNECTED=2, MQTT_EVENT_DATA=3;
struct esp_mqtt_client_config_t {
  struct {struct { const char *hostname; uint32_t port; int transport; } address;} broker;
  struct { const char *client_id; const char *username; struct { const char *password; } authentication; } credentials;
  struct { int keepalive; struct { const char *topic,*msg; int qos,retain; } last_will;} session;
  struct { int timeout_ms,reconnect_timeout_ms; } network;
};
struct ClientMock{};
using esp_mqtt_client_handle_t=ClientMock*;
struct esp_mqtt_event_t { esp_mqtt_client_handle_t client; const char *topic,*data; int topic_len,data_len,total_data_len,current_data_offset; bool retain,dup; };
using esp_mqtt_event_handle_t=esp_mqtt_event_t*;
using MockCallback=void(*)(void*,esp_event_base_t,int32_t,void*);
struct Publication {std::string topic,payload;bool retain;};
static std::vector<Publication> publications;
static std::vector<std::string> subscriptions;
static MockCallback mqtt_callback=nullptr;
static ClientMock mock_client;
static bool client_started=false;
inline esp_mqtt_client_handle_t esp_mqtt_client_init(const esp_mqtt_client_config_t *c){assert(c->broker.address.port&&c->session.last_will.retain);return &mock_client;}
inline int esp_mqtt_client_register_event(esp_mqtt_client_handle_t,int,MockCallback fn,void*){mqtt_callback=fn;return ESP_OK;}
inline int esp_mqtt_client_start(esp_mqtt_client_handle_t){client_started=true;return ESP_OK;}
inline int esp_mqtt_client_destroy(esp_mqtt_client_handle_t){client_started=false;return ESP_OK;}
inline int esp_mqtt_client_subscribe(esp_mqtt_client_handle_t,const char *t,int){subscriptions.emplace_back(t);return 1;}
inline int esp_mqtt_client_enqueue(esp_mqtt_client_handle_t,const char *t,const char *d,int,int,int r,bool){publications.push_back({t,d,r!=0});return 1;}
