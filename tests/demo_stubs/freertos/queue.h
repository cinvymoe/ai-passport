#pragma once

// Minimal in-memory FreeRTOS queue for the mahjong page runtime test (T6b).
// The firmware build resolves the real FreeRTOS queue.h; this header is only
// picked up on the host via -Itests/demo_stubs.
//
// Semantics mirror the cooperative demo_runtime model: a receive on an empty
// queue PARKS the running worker (vTaskSuspend), exactly like the other
// blocking primitives; the next test_run_worker() call re-enters the task
// entry, which drains the queue and parks again on empty. Only one task
// (mj_page_task) blocks on a queue in this codebase.
//
// State is file-local: include this header from at most one TU per test.

#include "demo_test_stubs.h"
#include <stdbool.h>
#include <string.h>

typedef struct test_queue *QueueHandle_t;

#ifndef TEST_QUEUE_SLOTS
#define TEST_QUEUE_SLOTS 8
#endif
#define TEST_QUEUE_CAPACITY 8
#define TEST_QUEUE_ITEM_MAX 64

struct test_queue {
    bool used;
    unsigned item_size;
    unsigned head;
    unsigned len;
    uint8_t buf[TEST_QUEUE_CAPACITY * TEST_QUEUE_ITEM_MAX];
};

static struct test_queue test_queues[TEST_QUEUE_SLOTS];

static inline QueueHandle_t xQueueCreate(unsigned length, unsigned item_size)
{
    if (length == 0 || length > TEST_QUEUE_CAPACITY ||
        item_size == 0 || item_size > TEST_QUEUE_ITEM_MAX) {
        return NULL;
    }
    for (int i = 0; i < TEST_QUEUE_SLOTS; ++i) {
        struct test_queue *queue = &test_queues[i];
        if (queue->used) continue;
        queue->used = true;
        queue->item_size = item_size;
        queue->head = 0;
        queue->len = 0;
        return queue;
    }
    return NULL;
}

static inline BaseType_t xQueueSend(QueueHandle_t queue, const void *item,
                                    TickType_t ticks)
{
    (void)ticks;
    struct test_queue *q = queue;
    if (q == NULL || !q->used || q->len >= TEST_QUEUE_CAPACITY) return pdFALSE;
    unsigned pos = (q->head + q->len) % TEST_QUEUE_CAPACITY;
    memcpy(q->buf + pos * q->item_size, item, q->item_size);
    q->len++;
    return pdTRUE;
}

static inline BaseType_t xQueueReceive(QueueHandle_t queue, void *item,
                                       TickType_t ticks)
{
    struct test_queue *q = queue;
    if (q == NULL || !q->used || q->len == 0) {
        if (ticks == portMAX_DELAY) {
            /* Empty queue: block like the RTOS would. Parks via longjmp;
             * a later test_run_worker() resumes the task from its entry. */
            vTaskSuspend(NULL);
        }
        return pdFALSE;
    }
    memcpy(item, q->buf + q->head * q->item_size, q->item_size);
    q->head = (q->head + 1) % TEST_QUEUE_CAPACITY;
    q->len--;
    return pdTRUE;
}

static inline void vQueueDelete(QueueHandle_t queue)
{
    struct test_queue *q = queue;
    if (q == NULL || !q->used) return;
    q->used = false;
    q->len = 0;
}
