#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "MQTTClient.h"
#include "MQTTClientPersistence.h"
#include "osal_debug.h"
#include "MQTTClient.h"
#include "los_memory.h"
#include "los_task.h"
#include "soc_osal.h"
#include "app_init.h"
#include "common_def.h"
#include "wifi_connect.h"
#include "watchdog.h"
#include "ssd1306.h"
#include "ssd1306_fonts.h"
#include "cjson_demo.h"
#include "aht20_test.h"
#include "aht20.h"
#include "pwm_demo.h"
#include "mqtt_demo.h"

#define ADDRESS "tcp://624a82a0b0.st1.iotda-device.cn-north-4.myhuaweicloud.com"
#define CLIENTID "6b1a690d7f2e6c302fb58467_147852369_0_0_2026121009"
#define TOPIC "MQTT Examples"
#define PAYLOAD "Hello World!"
#define QOS 1

#define CONFIG_WIFI_SSID "iPhone"       // 要连接的WiFi 热点账号
#define CONFIG_WIFI_PWD "123456789" // 要连接的WiFi 热点密码
#define MQTT_STA_TASK_PRIO 24
#define MQTT_STA_TASK_STACK_SIZE 0x1000
#define TIMEOUT 10000L
#define MSG_MAX_LEN 160   /* MQTT_msg 结构体约 152 字节（payload 128），队列节点必须 >= 结构体大小 */
#define MSG_QUEUE_SIZE 8  /* 深度 8 足够（原版32太深，8×160=1.3KB，省内存防堆溢出重启） */

static unsigned long g_msg_queue;
volatile MQTTClient_deliveryToken deliveredtoken;
char *g_username = "6b1a690d7f2e6c302fb58467_147852369"; // deviceId or nodeId
char *g_password = "dd3f9f9d5a8d0b929c144ba1fcb9f0ea81440547b9bf7049fa362526a9b99758";
MQTTClient client;
extern int MQTTClient_init(void);

/* 华为云同步命令必须回一条响应，否则控制台会报"设备命令响应失败或超时"。
 * 命令 topic: $oc/devices/{device_id}/sys/commands/request_id={request_id}
 * 响应 topic: $oc/devices/{device_id}/sys/commands/response/request_id={request_id}
 * request_id 从收到的 topic 里取，原样带回去。 */
static char g_request_id[64] = {0};
static volatile uint8_t g_cmd_need_resp = 0;

static void parse_request_id(const char *topic, char *out, uint32_t out_len)
{
    const char marker[] = "request_id=";
    const char *pos = NULL;
    uint32_t i = 0;

    if ((topic == NULL) || (out == NULL) || (out_len == 0)) {
        return;
    }
    out[0] = '\0';
    pos = strstr(topic, marker);
    if (pos == NULL) {
        return;
    }
    pos += sizeof(marker) - 1;
    while ((*pos != '\0') && (i < out_len - 1)) {
        out[i++] = *pos++;
    }
    out[i] = '\0';
}

void delivered(void *context, MQTTClient_deliveryToken dt)
{
    unused(context);
    printf("Message with token value %d delivery confirmed\r\n", dt);
    deliveredtoken = dt;
}
int msgArrved(void *context, char *topic_name, int topic_len, MQTTClient_message *message)
{
    unused(context);
    unused(topic_len);
    MQTT_msg *receive_msg = osal_kmalloc(sizeof(MQTT_msg), 0);
    if (receive_msg == NULL) {
        printf("msgArrved: kmalloc failed\r\n");
        return -1;
    }
    receive_msg->msg_type = EN_MSG_PARS;
    /* 修复：按 payloadlen 拷贝到内嵌数组并手动补 '\0'。
     * 原版直接存 message->payload 指针，回调返回后库释放该内存 -> 野指针；
     * 且 payload 不带 '\0'，printf 打印出乱码尾巴。现在两问题一起解决。 */
    uint32_t copy_len = (uint32_t)message->payloadlen;
    if (copy_len >= sizeof(receive_msg->receive_payload)) {
        copy_len = sizeof(receive_msg->receive_payload) - 1;
    }
    memcpy(receive_msg->receive_payload, message->payload, copy_len);
    receive_msg->receive_payload[copy_len] = '\0';
    printf("mqtt_message_arrive() success, the topic is %s, the payload is %s\r\n",
           topic_name, receive_msg->receive_payload);
    /* 记录 request_id，处理完命令后由 mqtt_task 回响应；不要在回调里 publish。 */
    parse_request_id(topic_name, g_request_id, sizeof(g_request_id));
    if (g_request_id[0] != '\0') {
        printf("command request_id = %s\r\n", g_request_id);
        g_cmd_need_resp = 1;
    }
    /* 非阻塞写：回调运行在 MQTT 客户端线程，队列满时绝不能 WAIT_FOREVER，
     * 否则会卡住整个 MQTT 客户端（心跳、上报全停）。满了就丢弃这条命令。 */
    uint32_t ret = osal_msg_queue_write_copy(g_msg_queue, receive_msg, sizeof(MQTT_msg), OSAL_MSGQ_NO_WAIT);
    if (ret != 0) {
        printf("cmd queue full, drop, ret = %#x\r\n", ret);
        g_cmd_need_resp = 0;
        osal_kfree(receive_msg);
        return -1;
    }
    return 1;
}

void connlost(void *context, char *cause)
{
    unused(context);
    printf("mqtt_connection_lost() error, cause: %s\n", cause);
}

int mqtt_subscribe(const char *topic)
{
    printf("subscribe start\r\n");
    MQTTClient_subscribe(client, topic, QOS);
    return 0;
}

int mqtt_publish(const char *topic, MQTT_msg *report_msg)
{
    MQTTClient_message pubmsg = MQTTClient_message_initializer;
    MQTTClient_deliveryToken token;
    int rc = 0;
    char *msg = make_json("environment", report_msg->temp, report_msg->humi);
    pubmsg.payload = msg;
    pubmsg.payloadlen = (int)strlen(msg);
    pubmsg.qos = QOS;
    pubmsg.retained = 0;
    rc = MQTTClient_publishMessage(client, topic, &pubmsg, &token);
    if (rc != MQTTCLIENT_SUCCESS) {
        printf("mqtt_publish failed\r\n");
    }
    printf("mqtt_publish(), the payload is %s, the topic is %s\r\n", msg, topic);
    osal_kfree(msg);
    msg = NULL;
    return rc;
}

/* 回同步命令响应：result_code=0 表示执行成功。
 * 注意 response topic 必须带回调 topic 里的同一个 request_id。 */
static int mqtt_publish_command_response(void)
{
    char resp_topic[160] = {0};
    static char resp_payload[] =
        "{\"result_code\":0,\"response_name\":\"COMMAND_RESPONSE\",\"paras\":{\"result\":\"success\"}}";
    MQTTClient_message pubmsg = MQTTClient_message_initializer;
    MQTTClient_deliveryToken token;
    int ret = 0;

    if (g_request_id[0] == '\0') {
        printf("command response skipped: no request_id\r\n");
        return -1;
    }
    ret = snprintf(resp_topic, sizeof(resp_topic),
                   "$oc/devices/%s/sys/commands/response/request_id=%s", g_username, g_request_id);
    if ((ret <= 0) || (ret >= (int)sizeof(resp_topic))) {
        printf("command response topic too long\r\n");
        return -1;
    }
    pubmsg.payload = resp_payload;
    pubmsg.payloadlen = (int)strlen(resp_payload);
    pubmsg.qos = QOS;
    pubmsg.retained = 0;
    ret = MQTTClient_publishMessage(client, resp_topic, &pubmsg, &token);
    if (ret != MQTTCLIENT_SUCCESS) {
        printf("command response publish failed, rc=%d\r\n", ret);
    } else {
        printf("command response sent, topic=%s, payload=%s\r\n", resp_topic, resp_payload);
    }
    return ret;
}

int mqtt_connect(void)
{
    MQTTClient_connectOptions conn_opts = MQTTClient_connectOptions_initializer;
    int rc;
    printf("start mqtt sync subscribe...\r\n");
    MQTTClient_init();
    MQTTClient_create(&client, ADDRESS, CLIENTID, MQTTCLIENT_PERSISTENCE_NONE, NULL);
    conn_opts.keepAliveInterval = 120; // 保持间隔为120秒，每120秒发送一次消息
    conn_opts.cleansession = 1;
    if (g_username != NULL) {
        conn_opts.username = g_username;
        conn_opts.password = g_password;
    }
    MQTTClient_setCallbacks(client, NULL, connlost, msgArrved, delivered);
    if ((rc = MQTTClient_connect(client, &conn_opts)) != MQTTCLIENT_SUCCESS) {
        printf("Failed to connect, return code %d\n", rc);
        return -1;
    }
    printf("connect success\r\n");
    return rc;
}

int mqtt_task(void)
{
    /* 按队列 msgSize(MSG_MAX_LEN)分配，与队列节点对齐，避免 read_copy 拷贝时越界 */
    MQTT_msg *report_msg = osal_kmalloc(MSG_MAX_LEN, 0);
    int ret = 0;
    /* 修复：LiteOS 要求读缓冲 >= 队列创建时的 msgSize(MSG_MAX_LEN=160)，
     * 而非结构体实际大小(约152)。152<160 会返回 READ_SIZE_TOO_SMALL(0xffffffff)。
     * 且 read_copy 每轮会把 resize 改写成实际读到的字节数(152)，故每轮读前必须重置为 MSG_MAX_LEN */
    uint32_t resize = MSG_MAX_LEN;
    char *beep_status = NULL;
    wifi_connect(CONFIG_WIFI_SSID, CONFIG_WIFI_PWD);
    ret = mqtt_connect();
    if (ret != 0) {
        printf("connect failed, result %d\n", ret);
    }
    osal_msleep(1000); // 1000等待连接成功
    char *cmd_topic = combine_strings(3, "$oc/devices/", g_username, "/sys/commands/#");
    ret = mqtt_subscribe(cmd_topic);
    if (ret < 0) {
        printf("subscribe topic error, result %d\n", ret);
    }
    char *report_topic = combine_strings(3, "$oc/devices/", g_username, "/sys/properties/report");
    while (1) {
        resize = MSG_MAX_LEN;   /* 每轮重置：上一轮 read_copy 把 resize 改成了实际字节数(152)，不重置第二轮就失败 */
        ret = osal_msg_queue_read_copy(g_msg_queue, report_msg, &resize, OSAL_WAIT_FOREVER);
        if (ret != 0) {
            printf("queue_read ret = %#x\r\n", ret);
            osal_kfree(report_msg);
            break;
        }
        if (report_msg != NULL) {
            printf("report_msg->msg_type = %d, report_msg->temp = %s\r\n", report_msg->msg_type, report_msg->temp);
            switch (report_msg->msg_type) {
                case EN_MSG_PARS:
                    beep_status = parse_json(report_msg->receive_payload);
                    pwm_task(beep_status);
                    /* 官方 sdk 范例也在这里回响应；稍等 200ms 再 publish 更稳。 */
                    if (g_cmd_need_resp) {
                        osal_msleep(200);
                        mqtt_publish_command_response();
                        g_cmd_need_resp = 0;
                        g_request_id[0] = '\0';
                    }
                    break;
                case EN_MSG_REPORT:
                    mqtt_publish(report_topic, report_msg);
                    break;
                default:
                    break;
            }
            /* 不 free report_msg：它是循环外一次分配的固定缓冲区，要反复使用。
             * 原版每轮 free 导致 use-after-free（下一轮往已释放内存里读） */
        }
        /* 删除原版每轮 sleep(1000)：mqtt_publish 内部已在等 PUBACK，再 sleep 会让
         * 消费速度(约2s/条)慢于环境任务生产(1s/条)，队列写满后环境任务永久阻塞，
         * 表现就是"上云后灯不闪、数据不更新"。read_copy 本身是阻塞读，空队列会自动等待。 */
    }
    return ret;
}

void environment_task_entry(void)
{
    MQTT_msg *mqtt_msg;
    environment_msg aht_msg;
    mqtt_msg = osal_kmalloc(sizeof(MQTT_msg), 0);
    // 检查内存分配
    if (mqtt_msg == NULL) {
        printf("Memory allocation failed\r\n");
        return;
    }
    aht20_init();
    pwm_init();
    key_led_init();
    uint16_t loop = 50; /* 初值50，首轮立即读传感器 */
    while (1) {
        key_led_poll(); /* 每20ms轮询按键，边沿触发红/绿切换 */
        if (++loop >= 50) {
            loop = 0;
            aht20_test_task(&aht_msg);
            mqtt_msg->msg_type = EN_MSG_REPORT;
            if ((aht_msg.temperature != 0) && (aht_msg.humidity != 0)) {
                sprintf(mqtt_msg->temp, "%.2f", aht_msg.temperature);
                sprintf(mqtt_msg->humi, "%.2f", aht_msg.humidity);
                printf("temperature = %s, humidity= %s\r\n", mqtt_msg->temp, mqtt_msg->humi);
                /* 非阻塞写：队列满时丢弃本条、不等待、不退出任务。
                 * 原来用 OSAL_WAIT_FOREVER + break，队列一满环境任务就永久卡死或退出，
                 * 于是灯不闪、传感器也不读了。丢一条上报不影响下一次循环。 */
                uint32_t ret = osal_msg_queue_write_copy(g_msg_queue, mqtt_msg, sizeof(MQTT_msg), OSAL_MSGQ_NO_WAIT);
                if (ret != 0) {
                    printf("queue full, drop this report, ret = %#x\r\n", ret);
                }
            }
        }
        osal_msleep(20); // 20ms轮询，50次=1s读一次传感器
    }
    osal_kfree(mqtt_msg);
}

static void mqtt_sample_entry(void)
{
    uint32_t ret;
    uapi_watchdog_disable();
    ret = osal_msg_queue_create("name", MSG_QUEUE_SIZE, &g_msg_queue, 0, MSG_MAX_LEN);
    if (ret != OSAL_SUCCESS) {
        printf("create queue failure!,error:%x\n", ret);
    }
    printf("create the queue success! queue_id = %d\n", g_msg_queue);
    osal_task *task_handle = NULL;
    osal_task *env_task_handle = NULL;
    osal_kthread_lock();
    task_handle = osal_kthread_create((osal_kthread_handler)mqtt_task, 0, "MqttDemoTask", MQTT_STA_TASK_STACK_SIZE);
    if (task_handle != NULL) {
        osal_kthread_set_priority(task_handle, MQTT_STA_TASK_PRIO);
        osal_kfree(task_handle);
    }
    env_task_handle =
        osal_kthread_create((osal_kthread_handler)environment_task_entry, 0, "EnvDemoTask", MQTT_STA_TASK_STACK_SIZE);
    if (env_task_handle != NULL) {
        osal_kthread_set_priority(env_task_handle, MQTT_STA_TASK_PRIO);
        osal_kfree(env_task_handle);
    }
    osal_kthread_unlock();
}

/* Run the udp_client_sample_task. */
app_run(mqtt_sample_entry);