#pragma once
#include <deque>
#include <cstdint>
#include <cstring>
struct QueueMock { std::deque<uint8_t> data; unsigned max; };
using QueueHandle_t=QueueMock*;
constexpr int pdTRUE=1;
inline QueueHandle_t xQueueCreate(unsigned n,unsigned size){assert(size==1);return new QueueMock{{},n};}
inline int xQueueReset(QueueHandle_t q){q->data.clear();return pdTRUE;}
inline int xQueueSend(QueueHandle_t q,const void *p,int){if(q->data.size()==q->max)return 0;uint8_t v;std::memcpy(&v,p,1);q->data.push_back(v);return pdTRUE;}
inline int xQueueReceive(QueueHandle_t q,void *p,int){if(q->data.empty())return 0;std::memcpy(p,&q->data.front(),1);q->data.pop_front();return pdTRUE;}
