#ifndef MQTT_DEMO_H
#define MQTT_DEMO_H

typedef enum {
    EN_MSG_PARS = 1,
    EN_MSG_REPORT = 2,
} en_msg_type_t;

typedef struct {
    int msg_type;
    char temp[10];
    char humi[10];
    /* 修复：原版是 char * 指针，指向 MQTT 库回调的 message->payload，
     * 回调返回后库会释放这块内存 -> 队列里传的是野指针 -> parse_json 解析失败，
     * 表现为命令下发"时灵时不灵、能开不能关"。改为内嵌数组，回调里当场拷贝。
     * 128 字节足够装下命令报文（{"paras":{"beep":"OFF"},...} 约 80 字节），
     * 比 256 省一半内存，避免 32KB 堆被撑爆导致反复重启。 */
    char receive_payload[128];
} MQTT_msg;

#endif