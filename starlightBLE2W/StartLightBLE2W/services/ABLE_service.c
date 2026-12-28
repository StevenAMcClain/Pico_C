// File: ABLE_service.c

#include "common.h"
#include "ABLE_service.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include <bluetooth.h>
#include <ble/att_db_util.h>

#include "conn.h"
#include "error.h"
#include "notifier.h"
#include "picopins.h"
#include "variables.h"

#include "io_service_bus.h"
#include "io_service_gpio.h"
#include "io_service_led.h"
#include "io_service_pwm.h"
#include "io_service_strip.h"

#include "variables.h"

#include <stdatomic.h>

#define MAX_ATT_VALUES 30

_Static_assert(MAX_ATT_VALUES <= 32, "changed_mask is a 32-bit mask");   // After the #define.

PRIVATE atomic_uint_fast32_t changed_mask = 0;

_Static_assert(MAX_CONNECTIONS <= 32, "cccd_notify is a 32-bit slot mask");



PRIVATE ATT_VALUE  Att_Values[MAX_ATT_VALUES] = {0};
PRIVATE ATT_VALUE* Att_Values_LastPtr = Att_Values;


PRIVATE uint16_t device_read(IOTYPE type, ATT_VALUE* att_value, uint8_t* val, size_t val_len)
{
    const ioserv_function_t* device = io_service_get_device(type);

    if (device && device->read) { return device->read(att_value, val, val_len); }

    return 0;
}


PRIVATE bool device_write(IOTYPE type, ATT_VALUE* att_value, const uint8_t* buffer, uint16_t buffer_size)
{
    const ioserv_function_t* device = io_service_get_device(type);

    if (device && device->write) { return device->write(att_value, buffer, buffer_size); }

    return false;
}

// Send the current value to every subscribed client.
PRIVATE void att_notify_subscribers(ATT_VALUE* att)
{
    if (!Att_Value_Notify_Mask(att)) { return; }

    uint8_t buffer[4] = {0};
    if (!att || att->value_len == 0 || att->value_len > sizeof buffer) { return; }
    uint16_t count = device_read(att->type, att, buffer, sizeof buffer);

    if (count && count <= sizeof buffer) { Att_Value_Notify(att, (const char*)buffer, count); }
}


PRIVATE ATT_VALUE* Att_Values_Find(handle_t handle)
{
    ATT_VALUE* ptr = Att_Values;

    while (ptr < Att_Values_LastPtr)
    {
        if ((handle == ptr->handle) || (handle == (ptr->handle + 1))) { return ptr; }
        ptr++;
    }

    return NULL;
}


PUBLIC bool Att_Values_Can_Add(const char* name)
{
    return name && *name
        && Att_Values_LastPtr < Att_Values + MAX_ATT_VALUES
        && !Var_Get(name);      // No duplicate names.
}


PUBLIC bool Att_Get_Val(uint32_t* valp, const uint8_t* buffer, uint16_t buffer_size)
{
    if (!valp || !buffer) { return false; }

         if (buffer_size == 1) { *valp = BUILD_VAL(buffer); }
    else if (buffer_size == 2) { *valp = BUILD_2_VAL(buffer); }
    else if (buffer_size == 4) { *valp = BUILD_4_VAL(buffer); }
    else
    {
        POST_ERROR("invalid len expect 1,2,4 got %d", buffer_size);
        return false;
    }
    return true;
}


// The variable module is the shared name registry.
// ATT_VALUE objects are stored in variable_t.user_data.
//
PUBLIC ATT_VALUE* Att_Values_Find_Name(const char* name)
{
    if (!name || !*name) { return NULL; }

    variable_t* var = Var_Get(name);

    if (!var || !(var->flags & VAR_FLAG_ATT_VALUE))
    {
        return NULL;
    }

    return (ATT_VALUE*)var->user_data;
}


PRIVATE bool att_value_width(const ATT_VALUE* att, uint16_t* width)
{
    if (!att || !width) { return false; }

    switch (att->value_len)
    {
        case 1: case 2: case 4: { *width = att->value_len; return true; }
        default: { return POST_ERROR("Invalid value length %u for '%s'!", att->value_len, att->name); }
    }
}


PRIVATE atom_t* Att_Var_Get(struct variable* var)
{
    if (!var || !var->user_data) { return NULL; }

    ATT_VALUE* att = var->user_data;

    uint16_t width;

    if (!att_value_width(att, &width)) { return NULL; }

    uint8_t buffer[4] = {0};

    uint16_t count = device_read(att->type, att, buffer, width);

    if (count != width)
    {
        POST_ERROR("Failed to read ATT value '%s'!", att->name);
        return NULL;
    }

    uint32_t value;

    switch (width)
    {
        case 1:
            value = BUILD_VAL(buffer);
            var->atom.type = ATOM_TYPE_BYTE;
            var->atom.data.b = (uint8_t)value;
            break;

        case 2:
            value = BUILD_2_VAL(buffer);
            var->atom.type = ATOM_TYPE_UINT;
            var->atom.data.ui = value;
            break;

        case 4:
            value = BUILD_4_VAL(buffer);
            var->atom.type = ATOM_TYPE_UINT;
            var->atom.data.ui = value;
            break;

        default:
            return NULL;
    }

    var->atom.flags = ATOM_FLAG_NONE;
    var->atom.next = 0;

    return &var->atom;
}


// Core 1 only. Passes pending writes on to the shell's watchers.
PUBLIC void Att_Poll_Changes(void)
{
    uint32_t mask = atomic_exchange(&changed_mask, 0);

    for (size_t i = 0; mask; ++i, mask >>= 1)
    {
        if (!(mask & 1u)) { continue; }

        // Var_Get refreshes the cached value and notifies watchers
        // only when the actual value has changed.
        (void)Var_Get(Att_Values[i].name);
    }
}


PRIVATE bool Att_Var_Set(struct variable* var, const atom_t* value)
{
    if (!var || !var->user_data || !value) { return POST_ERROR("Invalid ATT variable assignment!"); }

    ATT_VALUE* att = var->user_data;

    if (att)
    {
        if (att->type == IOTYPE_STRIP)
        {
            char buffer[100] = {0};
            const char* value_str = NULL;

            if (Atom_To_String(value, buffer, sizeof(buffer), &value_str))
            {
                if (!device_write(att->type, att, (uint8_t*)value_str, strlen(value_str))) 
                { 
                    return POST_ERROR("Device write failed for '%s'!", att->name); 
                }
            }
            else { return POST_ERROR("Invalid value for '%s'!", att->name); }
        }
        else
        {
            uint16_t width;

            if (!att_value_width(att, &width)) { return false; }

            // Do not permit negative signed values to wrap around.
            //
            if (value->type == ATOM_TYPE_INT && value->data.i < 0) { return POST_ERROR("Negative value assigned to '%s'!", att->name); }

            uint32_t val;

            if (!Atom_To_U32(value, &val))          { return POST_ERROR("Invalid numeric value for '%s'!", att->name); }
            if (width == 1 && val > UINT8_MAX)      { return POST_ERROR("Value out of range for '%s'!", att->name); }
            if (width == 2 && val > UINT16_MAX)     { return POST_ERROR("Value out of range for '%s'!", att->name); }

            if ((att->type == IOTYPE_PWM || att->type == IOTYPE_SERVO) && val > 1000) { return POST_ERROR("Value out of range for '%s'!", att->name); }

            uint8_t bytes[4] = { val, val >> 8, val >> 16, val >> 24 };
        
            if (!device_write(att->type, att, bytes, width)) { return POST_ERROR("Device write failed for '%s'!", att->name); }

            // Update the cached atom so Var_Update() can notify watchers.
            //
            var->atom.flags = ATOM_FLAG_NONE;
            var->atom.next = 0;

            if (width == 1)
            {
                var->atom.type = ATOM_TYPE_BYTE;
                var->atom.data.b = (uint8_t)val;
            }
            else
            {
                var->atom.type = ATOM_TYPE_UINT;
                var->atom.data.ui = val;
            }

            att_notify_subscribers(att);
        }
    }


    return true;
}


PUBLIC ATT_VALUE* Att_Values_Add(handle_t handle, const char* name, IOTYPE type, uintptr_t iohandle, uint16_t iohandle_unit, uint16_t value_len, uintptr_t value, const char* desc)
{
    ATT_VALUE* ptr = NULL;

    if (name && *name && Att_Values_LastPtr < Att_Values + MAX_ATT_VALUES)
    {
        ptr = Att_Values_LastPtr++;

        ptr->handle = handle;

        strncpy(ptr->name, name, sizeof(ptr->name) - 1);
        ptr->name[sizeof(ptr->name) - 1] = 0;

        ptr->type = type;
        ptr->iohandle = iohandle;
        ptr->iohandle_unit = iohandle_unit;
        ptr->value_len = value_len;
        ptr->value = value;

        if (desc)
        {
            strncpy(ptr->desc, desc, sizeof(ptr->desc) - 1);
            ptr->desc[sizeof(ptr->desc) - 1] = 0;
        }

        // Register the ATT value in the shared variable name registry.
        // Var_Register creates an ATOM_TYPE_ATT_VALUE entry and stores
        // the ATT_VALUE pointer in variable_t.user_data.
        //
        variable_t* var = Var_Register(name, ptr, Att_Var_Get, Att_Var_Set);

        if (!var)
        {
            // Registration failed (for example, duplicate name or
            // variable table full). Return the ATT slot to the pool.
            //
            --Att_Values_LastPtr;
            memset(ptr, 0, sizeof(*ptr));
            ptr = NULL;
        }
    }

    return ptr;
}


PUBLIC const ioserv_function_t* io_service_get_device(IOTYPE type)
{
    static const ioserv_function_t* device_list[] = // must stay in one to one with IOTYPE_TYPE enum!
    {
        NULL,                 // IOTYPE_NONE,   // 0
        &IOServ_GPIO_Input,   // IOTYPE_INPUT,  // 1
        &IOServ_GPIO_Output,  // IOTYPE_OUTPUT, // 2
        &IOServ_PWM,          // IOTYPE_PWM,    // 3
        &IOServ_Output_Bus,   // IOTYPE_BUS,    // 4
        &IOServ_Led,          // IOTYPE_LED,    // 5
        &IOServ_Strip,        // IOTYPE_STRIP,  // 6
        &IOServ_Servo,        // IOTYPE_SERVO,  // 7
    };

    return (type > IOTYPE_NONE && type < IOTYPE_MAX) ? device_list[type] : NULL;
}


PUBLIC bool Att_Apply_Write(handle_t handle, const uint8_t* buffer, uint16_t buffer_size)
{
    ATT_VALUE* att_value = Att_Values_Find(handle);

    if (!att_value) { return POST_ERROR("no att_value!"); }

    if (handle != att_value->handle) { return false; }      // CCCDs are handled per slot in IO_Service_Write().

    if (!buffer || buffer_size == 0) { return false; }
    
    bool ok = device_write(att_value->type, att_value, buffer, buffer_size);

    if (!ok) { POST_ERROR("can't handle iotype %d!\n", att_value->type); }

    if (ok)
    {
        att_notify_subscribers(att_value);
        atomic_fetch_or(&changed_mask, 1u << (att_value - Att_Values));
    }

    return ok;
}


PUBLIC uint16_t Att_Apply_Read(handle_t handle, uint8_t* buffer, uint16_t buffer_size)
{
    ATT_VALUE* att_value = Att_Values_Find(handle);

    if (!att_value) { POST_ERROR("no att_value!"); return 0; }

    if (handle != att_value->handle) { return 0; } // CCCDs are handled per slot in IO_Service_Read().

    if (!buffer || buffer_size == 0 || buffer_size > 4) { return 0; }

    uint16_t rval = device_read(att_value->type, att_value, buffer, buffer_size);

    if (rval > buffer_size) { return 0; }

    if (!rval) { POST_ERROR("can't handle iotype %d!\n", att_value->type); }

    return rval;
}


// -----------------------------------------------------------------------------
// Buffers and handles
// -----------------------------------------------------------------------------


PRIVATE uint8_t* next_uuid(void)
{
    static uint8_t _uuid[16] = { 0x00, 0x00, 0x00, 0x00, 0x00, 0x41, 0x42, 0x4C, 0x45, 0x42, 0x49, 0x54, 0x54, 0x45, 0x43, 0x48 };

    // Increment the 128-bit little-endian counter portion. Bytes 4..15 are the fixed ABLE vendor suffix.
    //
    for (size_t i = 0; i < 4; ++i)
    {
        if (++_uuid[i] != 0) { break; }
    }
    return _uuid;
}


PUBLIC handle_t New_Characteristic(const char* name, bool read_only, gatt_unit_t unit, gatt_format_t format, gatt_exponent_t exponent, IOTYPE type, uint8_t unit_id)
{
    uint8_t* uuid = next_uuid();

    handle_t handle = att_db_util_add_characteristic_uuid128(
        uuid,
        (read_only
            ? 0
            : (ATT_PROPERTY_WRITE | ATT_PROPERTY_WRITE_WITHOUT_RESPONSE))
            | ATT_PROPERTY_READ
            | ATT_PROPERTY_NOTIFY
            | ATT_PROPERTY_DYNAMIC,
        ATT_SECURITY_NONE,
        ATT_SECURITY_NONE,
        NULL,
        0);

    if (name && *name)
    {
        att_db_util_add_descriptor_uuid16(
            GATT_CHARACTERISTIC_USER_DESCRIPTION, // UUID 0x2901
            ATT_PROPERTY_READ,
            ATT_SECURITY_NONE,
            ATT_SECURITY_NONE,
            (uint8_t*)name,
            strlen(name));
    }

    uint8_t presentation[] =
    {
        format,                        // format
        exponent,                      // exponent
        GATT_UNIT(unit),               // unit
        GATT_NAMESPACE_BLUETOOTH_SIG,  // namespace
        type, unit_id                  // description
    };

    att_db_util_add_descriptor_uuid16(
        GATT_CHARACTERISTIC_PRESENTATION_FORMAT, // UUID 0x2904
        ATT_PROPERTY_READ,
        ATT_SECURITY_NONE,
        ATT_SECURITY_NONE,
        (uint8_t*)presentation,
        sizeof(presentation));

    return handle;
}


PUBLIC bool IO_Service_Handle_Match(uint16_t handle)
{
    return (bool)Att_Values_Find(handle);
}


PUBLIC int IO_Service_Write(int slot, handle_t handle, uint16_t transaction_mode, uint16_t offset, uint8_t* buffer, uint16_t buffer_size)
{
    UNUSED(transaction_mode);
    if (offset != 0) { return ATT_ERROR_INVALID_OFFSET; }

    ATT_VALUE* v = Att_Values_Find(handle);
    if (!v) { return ATT_ERROR_ATTRIBUTE_NOT_FOUND; }

    if (handle == v->handle)
    {
        if (!buffer || buffer_size == 0) { return ATT_ERROR_INVALID_ATTRIBUTE_VALUE_LENGTH; }
        return Att_Apply_Write(handle, buffer, buffer_size) ? ATT_ERROR_SUCCESS : ATT_ERROR_VALUE_NOT_ALLOWED;
    }

    // CCCD write: accept one or two bytes; only notification bit 0 is supported.
    if (slot < 0 || slot >= MAX_CONNECTIONS) { return ATT_ERROR_UNLIKELY_ERROR; }
    if (!buffer || (buffer_size != 1 && buffer_size != 2)) { return ATT_ERROR_INVALID_ATTRIBUTE_VALUE_LENGTH; }

    uint16_t cccd = (uint16_t)buffer[0] | (buffer_size == 2 ? (uint16_t)((uint16_t)buffer[1] << 8) : 0);
    if (cccd & (uint16_t)~0x0001u) { return ATT_ERROR_VALUE_NOT_ALLOWED; }

    uint_fast32_t bit = (uint_fast32_t)1u << slot;
    if (cccd & 1u) { atomic_fetch_or(&v->cccd_notify, bit); }
    else           { atomic_fetch_and(&v->cccd_notify, ~bit); }

    DBG(0, DEBUG_BLESERVICE, "CCCD write slot %d handle 0x%x = 0x%04x\n", slot, handle, cccd);
    return ATT_ERROR_SUCCESS;
}


PUBLIC uint16_t IO_Service_Read(int slot, handle_t handle, uint16_t offset, uint8_t* buffer, uint16_t buffer_size)
{
    ATT_VALUE* v = Att_Values_Find(handle);
    if (!v) { return 0; }

    uint8_t temp[4] = {0};
    uint16_t total = 0;
    if (handle == v->handle)
    {
        if (v->value_len > sizeof temp) { return 0; }
        total = Att_Apply_Read(handle, temp, sizeof temp);
    }
    else
    {
        if (slot < 0 || slot >= MAX_CONNECTIONS) { return 0; }
        bool on = (atomic_load(&v->cccd_notify) & ((uint_fast32_t)1u << slot)) != 0;
        little_endian_store_16(temp, 0, on ? 1 : 0);
        total = 2;
    }

    if (offset > total) { return 0; }

    uint16_t remaining = (uint16_t)(total - offset);

    if (!buffer) { return remaining; }

    uint16_t copied = remaining < buffer_size ? remaining : buffer_size;

    if (copied) { memcpy(buffer, temp + offset, copied); }

    return copied;
}


// Call on connect/disconnect so a new client starts unsubscribed.
PUBLIC void IO_Service_Reset(int slot)
{
    if (slot < 0 || slot >= MAX_CONNECTIONS) { return; }

    uint_fast32_t keep_mask = ~((uint_fast32_t)1u << slot);

    for (ATT_VALUE* p = Att_Values; p < Att_Values_LastPtr; ++p)
        atomic_fetch_and(&p->cccd_notify, keep_mask);
}

PUBLIC void IO_Service_Initialize(void)
{
    // The variable module must already have been initialized.
    // ATT values are registered as they are added.
    //
    att_db_util_add_service_uuid128(next_uuid());
}


PUBLIC uint32_t Att_Value_Notify_Mask(const ATT_VALUE* v)
{
    if (!v) { return 0; }

    uintptr_t p = (uintptr_t)v;
    uintptr_t first = (uintptr_t)&Att_Values[0];
    uintptr_t last = (uintptr_t)Att_Values_LastPtr;

    if (p < first || p >= last || ((p - first) % sizeof(ATT_VALUE)) != 0) { return 0; }
 
    return (uint32_t)atomic_load(&v->cccd_notify);
}


// Post to every client that enabled notifications on this value.
PUBLIC void Att_Value_Notify(const ATT_VALUE* v, const char* buffer, uint16_t size)
{
    uint32_t mask = Att_Value_Notify_Mask(v);

    for (int i = 0; i < MAX_CONNECTIONS; ++i)
    {
        if (mask & (1u << i))
        {
            Notifier_Post_buffer(i, v->handle, buffer, size);
        }
    }
}


PUBLIC const char* Att_Value_Type_String(ATT_VALUE* att_val)
{
    if (att_val)
    {
        IOTYPE type = att_val->type;

        if (type <= IOTYPE_MAX)
        {
            static const char* type_string[] = {"NONE", "INPUT", "OUTPUT", "PWM", "OUTBUS", "LED", "STRIP", "MAX"};

            return type_string[type];
        }
    }

    return "<?>";
}


PUBLIC void Att_Value_Pin_List(char** buffp, size_t* buffsizep, uint8_t* pin_list) 
{
    char* buff = *buffp;
    size_t buffsize = *buffsizep;

    // int count = MAX_BUS_PINS;

    while (*pin_list != BAD_PIN_NUMBER && buffsize)
    {
        snprintf(buff, buffsize, "%d%s", *pin_list, *(pin_list + 1) == BAD_PIN_NUMBER ? "" : ", ");

        size_t len = strlen(buff);
        buff += len;
        buffsize -= len;

        ++pin_list;
    }

    *buffp = buff;
    *buffsizep = buffsize;
}


PUBLIC void Dump_Srvs_List(char** buffp, size_t* buffsizep)
{
    if (buffp && buffsizep)
    {
        char* buff = *buffp;
        size_t buffsize = *buffsizep;

        if (buff && buffsize > 1)
        {
            *buff = 0;
            --buffsize;

            ATT_VALUE* ptr = Att_Values;

            snprintf(buff, buffsize, "\nStart.\n");

            size_t len = strlen(buff); buff += len; buffsize -= len;

            while (ptr < Att_Values_LastPtr)
            {
                IOTYPE type = ptr->type;
                const char* type_name = Att_Value_Type_String(ptr);

                snprintf(buff, buffsize, "%s\t%s\th= %2.2X, ", ptr->name, type_name, ptr->handle);

                len = strlen(buff); buff += len; buffsize -= len;

                switch (type)
                {
                    case IOTYPE_INPUT:
                    case IOTYPE_OUTPUT:
                    case IOTYPE_PWM:
                    case IOTYPE_SERVO:
                    {
                        snprintf(buff, buffsize, "pin(%d)", ptr->iohandle);
                        break;
                    }

                    case IOTYPE_OUTBUS:
                    {
                        uint8_t* bus_pins = (uint8_t*)ptr->iohandle;
                        char pbuff[100] = {0};
                        char* xbuff = pbuff;
                        size_t xbuffsize = sizeof(pbuff);

                        Att_Value_Pin_List(&xbuff, &xbuffsize, bus_pins);

                        snprintf(buff, buffsize, "pins(%s)", pbuff);
                        break;
                    }

                    case IOTYPE_LED:
                    {
                        uint32_t val = ptr->iohandle;

                        uint8_t red_val   =  val        & 0xFF;
                        uint8_t green_val = (val >> 8)  & 0xFF;
                        uint8_t blue_val  = (val >> 16) & 0xFF;
                        uint8_t white_val = (val >> 24) & 0xFF;

                        snprintf(buff, buffsize, "r %d g %d b %d w %d", red_val, green_val, blue_val, white_val);
                        break;
                    }

                    case IOTYPE_STRIP:
                    {
                        snprintf(buff, buffsize, "pin(%d)", ptr->iohandle);
                        break;
                    }

                    default: { POST_ERROR("Unknown type %d!", type); break; }
                }

                len = strlen(buff); buff += len; buffsize -= len;

                uint32_t notify_mask = Att_Value_Notify_Mask(ptr);

                if (notify_mask)
                {
                    snprintf(buff, buffsize, ", notify(0x%lX)", (unsigned long)notify_mask);        // Bit n = slot n. 

                    len = strlen(buff); buff += len; buffsize -= len;
                }

                if (*ptr->desc)
                {
                    snprintf(buff, buffsize, ", desc(%s)", ptr->desc);

                    len = strlen(buff); buff += len; buffsize -= len;
                }

                if (buffsize > 1) { *buff++ = '\n'; --buffsize; *buff = 0; }
                ptr++;
            }
            len = strlen(buff); buff += len; buffsize -= len;
        }
        *buffp = buff;
        *buffsizep = buffsize;
    }
}


// End of file: ABLE_service.c
