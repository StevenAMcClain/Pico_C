// File: picoflash.c

#include "common.h"
#include "picoflash.h"

#include <stdio.h>
#include <string.h>

#include <pico/flash.h>

#include "error.h"


PUBLIC uint8_t* Flash_Page_Number_To_Address(size_t page_number)
{
    uint8_t* address = BAD_FLASH_ADDRESS;

    if (page_number < MAX_FLASH_PAGE_NUMBER)
    {
        address = (uint8_t*)(FLASH_RESERVED_START + (page_number * FLASH_PAGE_SIZE));
    }
    return address;
}


PUBLIC uint8_t* Flash_Sector_Number_To_Address(size_t sector_number)
{
    uint8_t* address = BAD_FLASH_ADDRESS;

    if (sector_number < MAX_FLASH_SECTOR_NUMBER)
    {
        address = (uint8_t*)(FLASH_RESERVED_START + (sector_number * FLASH_SECTOR_SIZE));
    }
    return address;
}


PRIVATE uint32_t number_to_offset(size_t number, size_t size, size_t max)
{
    uint32_t offset = BAD_FLASH_OFFSET;

    if (number < max)
    {
        uint32_t flash_address = FLASH_RESERVED_START + (number * size);
        offset = flash_address - XIP_BASE;   // XIP_BASE = 0x10000000
    }
    return offset;
}

#define page_number_to_offset(number) number_to_offset(number, FLASH_PAGE_SIZE, MAX_FLASH_PAGE_NUMBER)
#define sector_number_to_offset(number) number_to_offset(number, FLASH_SECTOR_SIZE, MAX_FLASH_SECTOR_NUMBER)


//---------------------------------------------------------------------------------------------------------------------
PUBLIC bool Flash_Sector_Is_Blank(size_t sector_number)
//
// Check is a flash sector is actually blank.
// Return: true if whole sector is blank.
{
    uint8_t* ptr = Flash_Sector_Number_To_Address(sector_number);

    if (ptr != BAD_FLASH_ADDRESS)
    {
        size_t count = FLASH_SECTOR_SIZE / sizeof(*ptr);

        while (count--)
        {
            if (*ptr++ != 0xFF) { return false; }
        }
        return true;
    }
    return false;
}


PRIVATE void flash_sector_erase_handler(void *param)
//
// This function will be called when it's safe to call flash_range_erase.
{
    uintptr_t *p = (uintptr_t *)param;
    uint32_t offset = (uint32_t)p[0];
    flash_range_erase(offset, FLASH_SECTOR_SIZE);
}


PUBLIC int Flash_Erase_Sector(size_t sector_number)
{
    int result = PICO_ERROR_INVALID_ARG;
    uint32_t offset = sector_number_to_offset(sector_number);

    if (offset != BAD_FLASH_OFFSET)
    {
        if (!Flash_Sector_Is_Blank(sector_number))     // Already blank?
        {
            uintptr_t params[] = { (uintptr_t)offset };
            result = flash_safe_execute(flash_sector_erase_handler, params, UINT32_MAX);
            if (result)
                printf("Flash Erased: result %d\n", result);
        }
        else {result = PICO_OK; }
    }
    else { POST_ERROR("bad block_number %d", sector_number); }

    return result;
}


PUBLIC int Flash_Erase_All_Sectors(void)
{
    int result = PICO_OK;
    size_t sector_number = 0;

    while (result == PICO_OK && sector_number < MAX_FLASH_SECTOR_NUMBER)
    {
        result = Flash_Erase_Sector(sector_number);
        ++sector_number;
    }

    return result;
}


//---------------------------------------------------------------------------------------------------------------------

PRIVATE void flash_write_handler(void *param) 
//
// This function will be called when it's safe to call flash_range_program.
{
    uintptr_t *p = (uintptr_t *)param;
    uint32_t offset = (uint32_t)p[0];
    const uint8_t *data = (const uint8_t *)p[1];
    size_t size = (size_t)p[2];

    flash_range_program(offset, data, size);
}

static inline size_t round_down_to_page(size_t size)
{
    return size & ~(FLASH_PAGE_SIZE - 1);   // FLASH_PAGE_SIZE = 256
}

static inline size_t page_remaining(size_t size)
{
    return size & (FLASH_PAGE_SIZE - 1);
}

PUBLIC int Flash_Write_Buff(size_t page_number, const uint8_t* buff, size_t buff_size_bytes)
{
    int result = PICO_ERROR_INVALID_ARG;
    uint32_t offset = page_number_to_offset(page_number);

    if (buff && offset != BAD_FLASH_OFFSET)
    {
        uint32_t end_offset = offset + buff_size_bytes;

        if (end_offset <= MAX_FLASH_OFFSET)
        {
            size_t first_chunk  = round_down_to_page(buff_size_bytes);

            if (first_chunk > 0)            // Write full pages
            {
                uintptr_t params1[] = {
                    (uintptr_t)offset,
                    (uintptr_t)buff,
                    (uintptr_t)first_chunk
                };
                result = flash_safe_execute(flash_write_handler, params1, UINT32_MAX);
            }

            size_t second_chunk = page_remaining(buff_size_bytes);

            if (second_chunk > 0)            // Write partial page (if any)
            {
                uint8_t cbuff[FLASH_PAGE_SIZE];
                memset(cbuff, 0xFF, FLASH_PAGE_SIZE);
                memcpy(cbuff, buff + first_chunk, second_chunk);

                uintptr_t params2[] = {
                    (uintptr_t)(offset + first_chunk),
                    (uintptr_t)cbuff,
                    (uintptr_t)FLASH_PAGE_SIZE
                };
                result = flash_safe_execute(flash_write_handler, params2, UINT32_MAX);
            }
        }
        else { POST_ERROR("buff_size %u too big!", (unsigned)buff_size_bytes); }
    }
    else { POST_ERROR("bad arg: buff %p, page_number %u!", buff, (unsigned)page_number); }

    return result;
}


// EndFile: picoflash.c
