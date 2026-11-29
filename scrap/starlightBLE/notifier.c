// File: Notifier.c

#include "common.h"
#include "notifier.h"

#include <stdio.h>
#include <string.h>

#include <btstack.h>
#include <pico/util/queue.h>                          

#include "BLECore.h"
#include "error.h"


PUBLIC uint16_t Last_MTU = 0;


// -----------------------------------------------------------------------------
// Notification queue + state
// -----------------------------------------------------------------------------
 
typedef struct notification_buff
{
    uint16_t handle;
    const char* buffer;
    uint16_t buffer_size;

} notification_buff_t;


typedef struct notification
{
    queue_t queue;

    notification_buff_t buff;

} notification_t;


PRIVATE notification_t notification = {0};

#define MAX_NOTIFICATIONS_QUEUE 32

typedef struct notifier_context
{
    volatile bool pending;

} notifier_context_t;

PRIVATE notifier_context_t notifier_context = {0};


// -----------------------------------------------------------------------------
// BTstack run-loop task registration
// -----------------------------------------------------------------------------

PRIVATE btstack_context_callback_registration_t notifier_task;

// This runs INSIDE BTstack's main loop (safe)
static void notifier_task_handler(void *context) 
{
    if (connection_handle != HCI_CON_HANDLE_INVALID) 
    {
        att_server_request_can_send_now_event(connection_handle);
        notifier_context_t* notifier = context;
        if (notifier) { notifier->pending = false; }
    }
}


PUBLIC void Notifier_Initialize(void)
{
    queue_init(&notification.queue, sizeof(notification_buff_t), MAX_NOTIFICATIONS_QUEUE);

    notifier_task.callback = notifier_task_handler;
    notifier_task.context  = &notifier_context;
}


// -----------------------------------------------------------------------------
// Called to send updated data to the client via notification.
//
// This is called from the main thread, not the BLE thread.
// Buffer must remain valid until the notification is completed.
//
// Enqueue a notification (IRQ-safe)
//
PUBLIC bool Notifier_Post_buffer(uint16_t handle, const char* buffer, uint16_t buffer_size)
{
    bool result = false;

    if (handle && buffer && buffer_size && (connection_handle != HCI_CON_HANDLE_INVALID))
    {
        notification_buff_t buff = { handle, buffer, buffer_size };

        result = queue_try_add(&notification.queue, &buff);

        if (result)   // Successfully added to the queue, request a CAN-SEND-NOW event
        {
            if (!notifier_context.pending)   // is there a task pending?
            {
                notifier_context.pending = true;

                btstack_run_loop_execute_on_main_thread(&notifier_task);            // DO NOT call BTstack here (IRQ unsafe) Instead schedule a run-loop callback
            }
            else { printf("%s:CSN request already pending, queued anyway.\n", __func__); }
//            else { POST_ERROR("CSN request already pending, queued anyway.\n"); }
        }
        else { printf("%s:Queue is full, notification dropped.\n", __func__); }
//        else { POST_ERROR("Queue is full, notification dropped.\n"); }
    }
    return result;
}

// -----------------------------------------------------------------------------
// 
PUBLIC void Notifier_Post_String(uint16_t handle, const char* str)
{
    if (str && *str) { Notifier_Post_buffer(handle, str, strlen(str)); }
}


// -----------------------------------------------------------------------------
//
PUBLIC void Notifier_Process_Can_Send_Now_Event(void)
{
    notification_buff_t* note_buff = &notification.buff;

    if (!note_buff->buffer_size)
    {
        // Try to get a notification from the queue
        if (!queue_try_remove(&notification.queue, note_buff)) { return; }       // No notifications to send
    }

    if (note_buff->buffer_size)
    {
        Last_MTU = att_server_get_mtu(connection_handle);

        // printf("Notifier_Process_CSNE: MTU=%u\n", mtu);

        uint16_t send_size = note_buff->buffer_size;
        if (send_size > Last_MTU - 3) {send_size = Last_MTU - 3; } // Adjust size to fit within MTU

        // Send the notification
        int v = att_server_notify(connection_handle, note_buff->handle, (uint8_t*)note_buff->buffer, send_size);
        if (v) { POST_ERROR("Notifier_Process_CSNE: att_server_notify returns error %d\n", v); }
        else
        {
            note_buff->buffer_size -= send_size;

            if (!note_buff->buffer_size)
            {
                if (!queue_try_remove(&notification.queue, note_buff))
                {
                    note_buff->handle = 0; 
                    note_buff->buffer = NULL; 
                    note_buff->buffer_size = 0;
                    return;
                }
                // fresh entry loaded — send it from the start next time, don't offset
            }
            else
            {
                note_buff->buffer += send_size;
            }
            att_server_request_can_send_now_event(connection_handle);
            
            // buff->buffer_size -= send_size;

            // if (  (!buff->buffer_size)
            //    && (!queue_try_remove(&notification.queue, buff)) )
            // {
            //     buff->handle = 0;                // Notification fully sent, clear the notification
            //     buff->buffer = NULL;
            //     buff->buffer_size = 0;
            // }

            // if (buff->buffer_size)
            // {
            //     buff->buffer += send_size;  // Move the pointer forward
            //     att_server_request_can_send_now_event(connection_handle);  // Request next event to continue sending
            // }
        }
    }
}



// End of file: Notifier.c
