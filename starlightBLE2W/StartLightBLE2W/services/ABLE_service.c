
// File: ABLE_service.c

#include "common.h"
#include "ABLE_service.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include <bluetooth.h>
#include <ble/att_db_util.h>

// #include "config.h"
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


_Static_assert(MAX_CONNECTIONS <= 32, "cccd_notify is a 32-bit slot mask");


#define MAX_ATT_VALUES 30

PRIVATE ATT_VALUE Att_Values[MAX_ATT_VALUES] = {0};
PRIVATE ATT_VALUE* Att_Values_LastPtr = Att_Values;

// Bit n set = the client in slot n has notifications enabled on this value.
// Indexed like Att_Values[]. Written on core 0 (ATT write, connect, disconnect), read from either core.
PRIVATE volatile uint32_t cccd_notify[MAX_ATT_VALUES];


PRIVATE uint16_t device_read(
    IOTYPE type,
    ATT_VALUE* att_value,
    uint8_t* val,
    size_t val_len)
{
    const ioserv_function_t* device = io_service_get_device(type);

    if (device && device->read)
    {
        return device->read(att_value, val, val_len);
    }

    return 0;
}


PRIVATE bool device_write(IOTYPE type, ATT_VALUE* att_value, uint32_t val)
{
    const ioserv_function_t* device = io_service_get_device(type);

    if (device && device->write)
    {
        return device->write(att_value, val);
    }

    return false;
}


PRIVATE ATT_VALUE* Att_Values_Find(handle_t handle)
{
    ATT_VALUE* ptr = Att_Values;

    while (ptr < Att_Values_LastPtr)
    {
        if ((handle == ptr->handle)
         || (handle == (ptr->handle + 1)))
        {
            return ptr;
        }

        ptr++;
    }

    return NULL;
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
        case 1:
        case 2:
        case 4:
            *width = att->value_len;
            return true;

        default:
            return POST_ERROR(
                "Invalid value length %u for '%s'!",
                att->value_len,
                att->name);
    }
}


PRIVATE atom_t* Att_Var_Get(struct variable* var)
{
    if (!var || !var->user_data) { return NULL; }

    ATT_VALUE* att = var->user_data;

    uint16_t width;

    if (!att_value_width(att, &width)) { return NULL; }

    uint8_t buffer[4] = {0};

    uint16_t count = device_read(
        att->type,
        att,
        buffer,
        width);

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


PRIVATE bool Att_Var_Set(struct variable* var, const atom_t* value)
{
    if (!var || !var->user_data || !value)
    {
        return POST_ERROR("Invalid ATT variable assignment!");
    }

    ATT_VALUE* att = var->user_data;

    uint16_t width;

    if (!att_value_width(att, &width)) { return false; }

    // Do not permit negative signed values to wrap around.
    if (value->type == ATOM_TYPE_INT &&
        value->data.i < 0)
    {
        return POST_ERROR("Negative value assigned to '%s'!", att->name);
    }

    uint32_t val;

    if (!Atom_To_U32(value, &val))
    {
        return POST_ERROR("Invalid numeric value for '%s'!", att->name);
    }

    if (width == 1 && val > UINT8_MAX)
    {
        return POST_ERROR("Value out of range for '%s'!", att->name);
    }

    if (width == 2 && val > UINT16_MAX)
    {
        return POST_ERROR("Value out of range for '%s'!", att->name);
    }

    if (!device_write(att->type, att, val))
    {
        return POST_ERROR("Device write failed for '%s'!", att->name);
    }

    // Update the cached atom so Var_Update() can notify watchers.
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

    return true;
}



PUBLIC ATT_VALUE* Att_Values_Add(
    handle_t handle,
    const char* name,
    IOTYPE type,
    uintptr_t iohandle,
    uint16_t value_len,
    uintptr_t value,
    const char* desc)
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
        variable_t* var = Var_Register(name, ptr, Att_Var_Get, Att_Var_Set);

        if (!var)
        {
            // Registration failed (for example, duplicate name or
            // variable table full). Return the ATT slot to the pool.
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
    };

    return (type > IOTYPE_NONE && type < IOTYPE_MAX)
         ? device_list[type]
         : NULL;
}


PUBLIC bool Att_Apply_Write(
    handle_t handle,
    const uint8_t* buffer,
    uint16_t buffer_size)
{
    ATT_VALUE* att_value = Att_Values_Find(handle);

    if (!att_value)
    {
        return POST_ERROR("no att_value!");
//        return false;
    }

    if (handle != att_value->handle)
    {
        return false; // CCCDs are handled per slot in IO_Service_Write().
    }

    uint32_t val;

         if (buffer_size == 1) { val = BUILD_VAL(buffer); }
    else if (buffer_size == 2) { val = BUILD_2_VAL(buffer); }
    else if (buffer_size == 4) { val = BUILD_4_VAL(buffer); }
    else
    {
        POST_ERROR("invalid len expect 1,2,4 got %d", buffer_size);
        return false;
    }

    bool ok = device_write(att_value->type, att_value, val);

    if (!ok)
    {
        POST_ERROR("can't handle iotype %d!\n", att_value->type);
    }

if (ok)
{
    variable_t* var = Var_Get(att_value->name);

    if (var)
    {
        var->atom.flags = ATOM_FLAG_NONE;
        var->atom.next  = 0;

        if (att_value->value_len == 1)
        {
            var->atom.type = ATOM_TYPE_BYTE;
            var->atom.data.b = (uint8_t)val;
        }
        else
        {
            var->atom.type = ATOM_TYPE_UINT;
            var->atom.data.ui = val;
        }

        Var_Notify(var);
    }
}
    return ok;
}


PUBLIC uint16_t Att_Apply_Read(
    handle_t handle,
    uint8_t* buffer,
    uint16_t buffer_size)
{
    ATT_VALUE* att_value = Att_Values_Find(handle);

    if (!att_value)
    {
        POST_ERROR("no att_value!");
        return 0;
    }

    if (handle != att_value->handle)
    {
        return 0; // CCCDs are handled per slot in IO_Service_Read().
    }

    uint16_t rval = device_read(
        att_value->type,
        att_value,
        buffer,
        buffer_size);

    if (!rval)
    {
        POST_ERROR("can't handle iotype %d!\n", att_value->type);
    }

    return rval;
}


// -----------------------------------------------------------------------------
// Buffers and handles
// -----------------------------------------------------------------------------


PRIVATE uint8_t* next_uuid(void)
{
    static uint8_t _uuid[16] =
    {
        0x00, 0x00, 0x00, 0x00,
        0x00, 0x41, 0x42, 0x4C,
        0x45, 0x42, 0x49, 0x54,
        0x54, 0x45, 0x43, 0x48
    };

    ++_uuid[3];

    return _uuid;
}


PUBLIC handle_t New_Characteristic(
    const char* name,
    bool read_only,
    gatt_unit_t unit,
    gatt_format_t format,
    gatt_exponent_t exponent,
    IOTYPE type,
    uint8_t unit_id)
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


PUBLIC int IO_Service_Write(
    int slot,
    handle_t handle,
    uint16_t transaction_mode,
    uint16_t offset,
    uint8_t* buffer,
    uint16_t buffer_size)
{
    UNUSED(transaction_mode);
    UNUSED(offset);

    ATT_VALUE* v = Att_Values_Find(handle);

    if (!v)
    {
        return ATT_ERROR_ATTRIBUTE_NOT_FOUND;
    }

    if (handle == v->handle)
    {
        return Att_Apply_Write(handle, buffer, buffer_size)
             ? ATT_ERROR_SUCCESS
             : ATT_ERROR_VALUE_NOT_ALLOWED;
    }

    // CCCD write, per connection.
    // Accept a 1-byte write (high byte 0) because some stacks send it.
    if (slot < 0 || slot >= MAX_CONNECTIONS)
    {
        return ATT_ERROR_UNLIKELY_ERROR;
    }

    if (!buffer || buffer_size < 1)
    {
        return ATT_ERROR_INVALID_ATTRIBUTE_VALUE_LENGTH;
    }

    uint16_t cccd =
        buffer[0] |
        (buffer_size >= 2 ? (uint16_t)(buffer[1] << 8) : 0);

    uint32_t bit = 1u << slot;
    size_t i = (size_t)(v - Att_Values);

    if (cccd & 0x0001)
    {
        cccd_notify[i] |= bit;
    }
    else
    {
        cccd_notify[i] &= ~bit;
    }

    DBG(0, DEBUG_BLESERVICE,
        "CCCD write slot %d handle 0x%x = 0x%04x\n",
        slot, handle, cccd);

    return ATT_ERROR_SUCCESS;
}


PUBLIC uint16_t IO_Service_Read(
    int slot,
    handle_t handle,
    uint16_t offset,
    uint8_t* buffer,
    uint16_t buffer_size)
{
    UNUSED(offset);

    ATT_VALUE* v = Att_Values_Find(handle);

    if (!v)
    {
        return 0;
    }

    if (handle == v->handle)
    {
        return Att_Apply_Read(handle, buffer, buffer_size);
    }

    // CCCD read: 2 bytes, little-endian. 0x0001 = notifications on.
    bool on = (slot >= 0 && slot < MAX_CONNECTIONS)
           && (cccd_notify[v - Att_Values] & (1u << slot));

    if (buffer && buffer_size >= 2)
    {
        little_endian_store_16(buffer, 0, on ? 0x0001 : 0x0000);
    }

    return 2;
}


// Call from core 0 on connect and on disconnect,
// so a new client starts unsubscribed.
PUBLIC void IO_Service_Reset(int slot)
{
    if (slot < 0 || slot >= MAX_CONNECTIONS)
    {
        return;
    }

    for (size_t i = 0; i < MAX_ATT_VALUES; ++i)
    {
        cccd_notify[i] &= ~(1u << slot);
    }
}


PUBLIC void IO_Service_Initialize(void)
{
    // The variable module must already have been initialized.
    // ATT values are registered as they are added.
    att_db_util_add_service_uuid128(next_uuid());
}


PUBLIC uint32_t Att_Value_Notify_Mask(const ATT_VALUE* v)
{
    return v ? cccd_notify[v - Att_Values] : 0;
}


// Post to every client that enabled notifications on this value.
PUBLIC void Att_Value_Notify(
    const ATT_VALUE* v,
    const char* buffer,
    uint16_t size)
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
            static const char* type_string[] =
            {
                "NONE",
                "INPUT",
                "OUTPUT",
                "PWM",
                "OUTBUS",
                "LED",
                "STRIP",
                "MAX"
            };

            return type_string[type];
        }
    }

    return "<?>";
}


PUBLIC void Att_Value_Pin_List(
    char** buffp,
    size_t* buffsizep,
    uint8_t* pin_list)
{
    char* buff = *buffp;
    size_t buffsize = *buffsizep;

    // int count = MAX_BUS_PINS;

    while (*pin_list != BAD_PIN_NUMBER && buffsize)
    {
        snprintf(
            buff,
            buffsize,
            "%d%s",
            *pin_list,
            *(pin_list + 1) == BAD_PIN_NUMBER ? "" : ", ");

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

            size_t len = strlen(buff);
            buff += len;
            buffsize -= len;

            while (ptr < Att_Values_LastPtr)
            {
                IOTYPE type = ptr->type;
                const char* type_name = Att_Value_Type_String(ptr);

                snprintf(
                    buff,
                    buffsize,
                    "%s\t%s\th= %2.2X, ",
                    ptr->name,
                    type_name,
                    ptr->handle);

                len = strlen(buff);
                buff += len;
                buffsize -= len;

                switch (type)
                {
                    case IOTYPE_INPUT:
                    case IOTYPE_OUTPUT:
                    case IOTYPE_PWM:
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

                        Att_Value_Pin_List(
                            &xbuff,
                            &xbuffsize,
                            bus_pins);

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

                        snprintf(
                            buff,
                            buffsize,
                            "r %d g %d b %d w %d",
                            red_val,
                            green_val,
                            blue_val,
                            white_val);
                        break;
                    }

                    case IOTYPE_STRIP:
                    {
                        snprintf(buff, buffsize, "pin(%d)", ptr->iohandle);
                        break;
                    }

                    default:
                    {
                        POST_ERROR("Unknown type %d!", type);
                        break;
                    }
                }

                len = strlen(buff);
                buff += len;
                buffsize -= len;

                uint32_t notify_mask = Att_Value_Notify_Mask(ptr);

                if (notify_mask)
                {
                    snprintf(
                        buff,
                        buffsize,
                        ", notify(0x%lX)",
                        (unsigned long)notify_mask); // Bit n = slot n.

                    len = strlen(buff);
                    buff += len;
                    buffsize -= len;
                }

                if (*ptr->desc)
                {
                    snprintf(
                        buff,
                        buffsize,
                        ", desc(%s)",
                        ptr->desc);

                    len = strlen(buff);
                    buff += len;
                    buffsize -= len;
                }

                *buff++ = '\n';
                --buffsize;
                *buff = 0;

                ptr++;
            }

            len = strlen(buff);
            buff += len;
            buffsize -= len;
        }

        *buffp = buff;
        *buffsizep = buffsize;
    }
}


// End of file: ABLE_service.c
