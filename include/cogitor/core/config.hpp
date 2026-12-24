#pragma once

#if __has_include(<cogitor/core/config_generated.hpp>)
#include <cogitor/core/config_generated.hpp>
#endif

#ifndef COGITOR_LOOP_MAX_TIMERS
#define COGITOR_LOOP_MAX_TIMERS 8
#endif
#ifndef COGITOR_LOOP_MAX_POSTS
#define COGITOR_LOOP_MAX_POSTS 16
#endif
#ifndef COGITOR_LOOP_MAX_LISTENERS
#define COGITOR_LOOP_MAX_LISTENERS 8
#endif
#ifndef COGITOR_JSON_MAX_DEPTH
#define COGITOR_JSON_MAX_DEPTH 8
#endif
#ifndef COGITOR_APP_MAX_SERVICES
#define COGITOR_APP_MAX_SERVICES 12
#endif
#ifndef COGITOR_MQTT_RX_BUF
#define COGITOR_MQTT_RX_BUF 1024
#endif
#ifndef COGITOR_MQTT_TOPIC_MAX
#define COGITOR_MQTT_TOPIC_MAX 128
#endif
#ifndef COGITOR_MQTT_MAX_SUBS
#define COGITOR_MQTT_MAX_SUBS 8
#endif
#ifndef COGITOR_IOT_MAX_RPC
#define COGITOR_IOT_MAX_RPC 16
#endif
#ifndef COGITOR_IOT_RPC_METHOD_MAX
#define COGITOR_IOT_RPC_METHOD_MAX 32
#endif
#ifndef COGITOR_IOT_RPC_PARAMS_MAX
#define COGITOR_IOT_RPC_PARAMS_MAX 256
#endif
#ifndef COGITOR_IOT_RESP_BUF
#define COGITOR_IOT_RESP_BUF 512
#endif
