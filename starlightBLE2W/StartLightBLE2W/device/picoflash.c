// File: picoflash.c

#include "common.h"
#include "picoflash.h"

#include <stdio.h>
#include <string.h>

#include <hardware/dma.h>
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


PRIVATE void wait_for_xip_dma(void)
//
// Wait for any DMA still reading from XIP space (flash or PSRAM).
// Call only from a flash_safe_execute handler, so no new transfer can be started by an IRQ.
{
    for (uint chan = 0; chan < NUM_DMA_CHANNELS; ++chan)
    {
        while (dma_channel_is_busy(chan))
        {
            uintptr_t addr = dma_channel_hw_addr(chan)->read_addr;

            if (addr < XIP_BASE || addr >= SRAM_BASE) { break; }    // Not reading XIP.

            tight_loop_contents();
        }
    }
}


PRIVATE void flash_sector_erase_handler(void *param)
//
// This function will be called when it's safe to call flash_range_erase.
{
    uintptr_t *p = (uintptr_t *)param;
    uint32_t offset = (uint32_t)p[0];
    wait_for_xip_dma();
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

    wait_for_xip_dma();
    flash_range_program(offset, data, size);
}

PUBLIC int Flash_Write_Buff(size_t page_number, const uint8_t* buff, size_t buff_size_bytes)
//
// buff may be anywhere (SRAM, flash or PSRAM): each page is copied to SRAM before programming.
// Stops at the first failed page.
{
    int result = PICO_ERROR_INVALID_ARG;
    uint32_t offset = page_number_to_offset(page_number);

    if (buff && offset != BAD_FLASH_OFFSET)
    {
        if (buff_size_bytes <= MAX_FLASH_OFFSET - offset)
        {
            uint8_t page[FLASH_PAGE_SIZE];      // On the stack, so in SRAM.
            size_t done = 0;

            while (done < buff_size_bytes)
            {
                size_t chunk = buff_size_bytes - done;

                if (chunk > FLASH_PAGE_SIZE) { chunk = FLASH_PAGE_SIZE; }

                memset(page, 0xFF, FLASH_PAGE_SIZE);    // Pad a partial last page.
                memcpy(page, buff + done, chunk);

                uintptr_t params[] = {
                    (uintptr_t)(offset + done),
                    (uintptr_t)page,
                    (uintptr_t)FLASH_PAGE_SIZE
                };
                result = flash_safe_execute(flash_write_handler, params, UINT32_MAX);

                if (result != PICO_OK) { break; }

                done += chunk;
            }
        }
        else { POST_ERROR("buff_size %u too big!", (unsigned)buff_size_bytes); }
    }
    else { POST_ERROR("bad arg: buff %p, page_number %u!", buff, (unsigned)page_number); }

    return result;
}


// EndFile: picoflash.c
