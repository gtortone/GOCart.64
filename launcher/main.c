/*
 * Copyright (c) 2019-2025 Kim Jørgensen
 *
 * This software is provided 'as-is', without any express or implied
 * warranty.  In no event will the authors be held liable for any damages
 * arising from the use of this software.
 *
 * Permission is granted to anyone to use this software for any purpose,
 * including commercial applications, and to alter it and redistribute it
 * freely, subject to the following restrictions:
 *
 * 1. The origin of this software must not be misrepresented; you must not
 *    claim that you wrote the original software. If you use this software
 *    in a product, an acknowledgment in the product documentation would be
 *    appreciated but is not required.
 * 2. Altered source versions must be plainly marked as such, and must not be
 *    misrepresented as being the original software.
 * 3. This notice may not be removed or altered from any source distribution.
 *
 ******************************************************************************
 * Derived from Draco Browser V1.0C 8 Bit (27.12.2009)
 * Created 2009 by Sascha Bader
 *
 * The code can be used freely as long as you retain
 * a notice describing original source and author.
 *
 * THE PROGRAMS ARE DISTRIBUTED IN THE HOPE THAT THEY WILL BE USEFUL,
 * BUT WITHOUT ANY WARRANTY. USE THEM AT YOUR OWN RISK!
 *
 * Newer versions might be available here: http://www.sascha-bader.de/html/code.html
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdbool.h>
#include <ctype.h>
#include <conio.h>
#include <cbm.h>
#include <errno.h>
#include <joystick.h>
#include "screen.h"
#include "dir.h"
#include "base.h"
#include "kff_data.h"
#include "ef3usb_loader.h"
#include "disk.h"
#include "launcher_asm.h"

/* declarations */
static void mainLoopEF3(void);
static void mainLoopKFF(void);
static void textReaderLoop(void);
static uint8_t menuLoop(void);

static void updateScreen(void);
static void help(void);
static bool isSearchChar(uint8_t c);
static uint8_t search(uint8_t c);
static uint8_t editText(void);
static void showDir(void);
static void updateDir(uint8_t last_selected);
static void printDirPage(void);
static void printElement(uint8_t pos);

static const char *kff_read_text(void);
static void showKFFMessage(uint8_t color);
static void showMessage(const char *text, uint8_t color);

/* definitions */
#define EF3_USB_CMD_LEN 12

static bool isC128 = false;

static char linebuffer[SCREENW+1];
static char inputBuffer[SEARCH_LENGTH+1];
static char searchBuffer[SEARCH_LENGTH+1];
static char editBuffer[EDIT_TEXT_LENGTH+1];
static uint8_t searchLen = 0;
static uint8_t *bigBuffer = NULL;
static uint16_t *pageBuffer = NULL;
static Directory *dir = NULL;

#define PROGRAM_NAME_VER "GOCart.64 v" GOCART_VER

// Place program name in the start of the output file
// so it can be read by the firmware
#pragma rodata-name (push, "LOWCODE")
const char programNameVer[FW_NAME_SIZE] = PROGRAM_NAME_VER;
#pragma rodata-name (pop)

// status bars (SCREENW characters), built by initBars()
static char programBar[SCREENW+1];      // name and version, centered
static char menuBar[SCREENW+1];         // name and version, help key

// clear the screen, without the selection bar
static void clearScreen(void)
{
    selbar_row = SELBAR_OFF;
    clrscr();
}

static void initBars(void)
{
    uint8_t len = strlen(PROGRAM_NAME_VER);

    memset(programBar, ' ', SCREENW);
    programBar[SCREENW] = 0;
    memcpy(programBar + (SCREENW - len) / 2, PROGRAM_NAME_VER, len);

    memset(menuBar, ' ', SCREENW);
    menuBar[SCREENW] = 0;
    memcpy(menuBar + 1, PROGRAM_NAME_VER, len);
    memcpy(menuBar + SCREENW - 10, "<F1> Help", 9);
}

int main(void)
{
    uint8_t i, tmp, tst;
    initBars();
    initScreen(BORDERC, BGC, TEXTC);
    selbar_color = SELC;
    selbar_bg = BGC;
    selbar_init();

    dir = (Directory *)malloc(sizeof(Directory));
    bigBuffer = (uint8_t *)dir;
    pageBuffer = (uint16_t *)dir;

    if (dir == NULL)
    {
        showMessage("Failed to allocate memory.", ERRORC);
        while (true);
    }

    if (joy_install(&joy_static_stddrv) != JOY_ERR_OK)
    {
        showMessage("Failed to install joystick driver.", ERRORC);
        while (true);
    }

    isC128 = is_c128() != 0;

    if (USB_STATUS == KFF_ID_VALUE) // KFF mode
    {
        mainLoopKFF();
    }
    else    // EF3 mode
    {
        // We can also end up here if there is a hardware problem
        // Test EF3 RAM to make sure we are indeed in EF3 mode
        tst = tmp = EF_RAM_TEST;
        for (i=0; i<=8; i++)
        {
            if (EF_RAM_TEST != tst)
            {
                showMessage("Communication with cartridge failed.", ERRORC);
                cprintf("Check hardware");
                while (true);
            }
            EF_RAM_TEST = tst = 1<<i;
        }
        EF_RAM_TEST = tmp;

        mainLoopEF3();
    }

    free(dir);
    return 0;
}

static void mainLoopEF3(void)
{
    uint8_t i;
    const char *cmd;

    // Get command from Kung Fu Flash cartridge using the EF3 USB protocol
    for (i=0; i<EF3_USB_CMD_LEN; i++)
    {
        cmd = ef3usb_check_cmd();
    }

    while (true)
    {
        if (cmd == NULL)
        {
            showMessage("Communicating with USB...", WARNC);
        }
        else if (strcmp(cmd, "prg") == 0)   // Load PRG
        {
            ef3usb_send_str("load");
            ef3usb_load_and_run();
        }
        else if (strcmp(cmd, "bas") == 0)   // BASIC command at start-up
        {
            ef3usb_send_str("type");
            ef3usb_type_and_run();
        }
        else
        {
            showMessage("Received unsupported command.", ERRORC);
            cprintf("Command: %s", cmd);
            ef3usb_send_str("etyp");
        }

        while (!(cmd = ef3usb_check_cmd()));
    }
}

static void mainLoopKFF(void)
{
    const char *text;
    uint8_t cmd, reply, cxy[3];
    uint16_t cmd_wait = 0;

    // Get command from Kung Fu Flash cartridge using the KFF protocol
    while (!(cmd = KFF_GET_COMMAND()) || cmd >= REPLY_OK)
    {
        if (++cmd_wait > 10000)
        {
            cmd_wait = 0;
            showMessage("Waiting for command from cartridge.", ERRORC);
            cprintf("Command: %x", cmd);
        }
    }

    while (true)
    {
        reply = REPLY_OK;
        switch (cmd)
        {
            case CMD_NONE:
                break;

            case CMD_MESSAGE:
                showKFFMessage(TEXTC);
                break;

            case CMD_WARNING:
                showKFFMessage(WARNC);
                waitKey();
                kff_wait_for_sync();
                break;

            case CMD_FLASH_MESSAGE:
                showKFFMessage(TEXTC);
                textcolor(ERRORC);
                cprintf("PLEASE DO NOT POWER OFF OR RESET");
                kff_wait_for_sync();
                break;

            case CMD_TEXT:
            case CMD_TEXT_WAIT:
                kff_receive_data(&cxy, sizeof(cxy));
                text = kff_read_text();
                textcolor(cxy[0]);
                cputsxy(cxy[1], cxy[2], text);
                if (cmd == CMD_TEXT_WAIT)
                {
                    kff_wait_for_sync();
                }
                break;

            case CMD_TEXT_READER:
                textReaderLoop();
                wait_for_reset();
                break;

            case CMD_MENU:
                cmd = menuLoop();
                continue;

            case CMD_WAIT_SYNC:
                clearScreen();
                kff_wait_for_sync();
                break;

            case CMD_MOUNT_DISK:
                disk_mount_and_load();
                break;

            case CMD_WAIT_RESET:
                wait_for_reset();
                break;

            default:
                showMessage("Communication with cartridge failed.", ERRORC);
                cprintf("Unexpected command: %x", cmd);
                break;
        }

        cmd = kff_send_reply(reply);
    }
}

static const char *kff_read_text(void)
{
    uint16_t size;
    kff_receive_data(&size, 2);
    kff_receive_data(bigBuffer, size);
    bigBuffer[size] = 0;

    return bigBuffer;
}

static void showKFFMessage(uint8_t color)
{
    const char *text = kff_read_text();
    showMessage(text, color);
}

static void showTextPage(uint16_t page)
{
    uint8_t i, chr, last_c = 0;

    clearScreen();
    revers(1);
    textcolor(BACKC);
    gotoxy(0, 0);
    KFF_READ_PTR = 0;
    for (i=0; i<DIR_NAME_LENGTH; i++)
    {
        cputc(KFF_DATA);
    }
    cputc(' ');
    cputsxy(0, BOTTOM, programBar);
    revers(0);
    textcolor(TEXTC);
    gotoxy(0, 1);

    KFF_READ_PTR = pageBuffer[page];
    while (true)
    {
        chr = KFF_DATA;
        if (!chr || wherey() >= 24)
        {
            (KFF_READ_PTR)--;
            break;
        }

        if (chr == 0x0a && last_c != 0x0d)  // Handle line endings
        {
            cputs("\r\n");
        }
        else if (chr == 0x09)   // Handle tab
        {
            if ((wherex() % 2) == 0)
            {
                cputs("  ");
            }
            else
            {
                cputc(' ');
            }
        }
        else
        {
            cputc(chr);
        }

        last_c = chr;
    }

    pageBuffer[page + 1] = KFF_READ_PTR;
}

static void textReaderLoop(void)
{
    uint8_t c;
    uint16_t size, page = 0;

    KFF_READ_PTR = DIR_NAME_LENGTH;
    kff_receive_data(&size, 2);
    size++;
    pageBuffer[0] = KFF_READ_PTR;
    showTextPage(0);

    waitRelease();
    while (true)
    {
        c = keyHit() ? cgetc() : getJoy();
        switch (c)
        {
            case CH_ENTER:
            case CH_SHIFT_ENTER:
            case CH_DEL:
            case CH_STOP:
                return;

            case CH_HOME:
            case CH_FIRE_LEFT:
            case CH_FIRE_UP:
                page = 0;
                showTextPage(page);
                break;

            case CH_CURS_DOWN:
            case CH_CURS_RIGHT:
                if (KFF_READ_PTR < size && page < (sizeof(Directory)/2))
                {
                    showTextPage(++page);
                }
                break;

            case CH_CURS_LEFT:
            case CH_CURS_UP:
                if (page)
                {
                    showTextPage(--page);
                }
                break;

            default:
                break;
        }
    }
}

static void updateScreen(void)
{
    clearScreen();
    revers(0);
    textcolor(BACKC);
    drawFrame();
    revers(1);
    cputsxy(0, BOTTOM, menuBar);
    revers(0);

    showDir();
}

static uint8_t menuLoop(void)
{
    uint8_t c, last_selected = 0;
    uint8_t data, cmd, reply;

    memset(dir, 0, sizeof(Directory));
    updateScreen();

    cmd = CMD_NONE;
    kff_send_size_data(searchBuffer, searchLen);
    reply = REPLY_DIR;

    while (true)
    {
        if (cmd != CMD_NONE || reply != REPLY_OK)
        {
            cmd = kff_send_reply_progress(reply);
        }

        reply = REPLY_OK;
        switch (cmd)
        {
            case CMD_NONE:
                break;

            case CMD_READ_DIR:
                readDir(dir);
                showDir();
                waitRelease();
                continue;

            case CMD_READ_DIR_PAGE:
                if (!readDirPage(dir))
                {
                    dir->selected = last_selected;
                }

                if (dir->selected >= dir->no_of_elements)
                {
                    dir->selected =
                        dir->no_of_elements ? dir->no_of_elements-1 : 0;
                }

                if (dir->selected < dir->text_elements)
                {
                    dir->selected = dir->text_elements;
                }

                showDir();
                continue;

            case CMD_EDIT_TEXT:
                reply = editText();
                continue;           // send the text at once

            default:
                return cmd;
        }

        c = keyHit() ? cgetc() : getJoy();
        switch (c)
        {
            case CH_NONE:
                break;

            // --- start / enter directory
            case CH_ENTER:
            case CH_SHIFT_ENTER:
                if (dir->no_of_elements)
                {
                    data = dir->selected;
                    if (isC128)
                    {
                        data |= SELECT_FLAG_C128;
                    }
                    if (c == CH_SHIFT_ENTER)
                    {
                        data |= SELECT_FLAG_OPTIONS;
                    }

                    KFF_SEND_BYTE(data);
                    reply = REPLY_SELECT;
                }
                break;

            // --- leave directory
            case CH_DEL:
            case CH_FIRE_LEFT:
                if (searchBuffer[0] && *dir->name != ' ')
                {
                    reply = search(c);
                }
                else
                {
                    reply = REPLY_DIR_UP;
                }
                break;

            // --- root directory
            case CH_HOME:
                if (searchBuffer[0] && *dir->name != ' ')
                {
                    reply = search(c);
                }
                else
                {
                    reply = REPLY_DIR_ROOT;
                }
                break;

            case CH_CURS_DOWN:
                if (dir->no_of_elements)
                {
                    last_selected = dir->selected;
                    if ((dir->selected+1) < dir->no_of_elements)
                    {
                        dir->selected++;
                        updateDir(last_selected);
                    }
                    else if (dir->no_of_elements == MAX_ELEMENTS_PAGE)
                    {
                        dir->selected = 0;
                        reply = REPLY_DIR_NEXT_PAGE;
                    }
                }
                break;

            case CH_CURS_UP:
                if (dir->no_of_elements)
                {
                    last_selected = dir->selected;
                    if (dir->selected > dir->text_elements)
                    {
                        dir->selected--;
                        updateDir(last_selected);
                    }
                    else
                    {
                        dir->selected = MAX_ELEMENTS_PAGE-1;
                        reply = REPLY_DIR_PREV_PAGE;
                    }
                }
                break;

            case CH_CURS_RIGHT:
                if (dir->no_of_elements)
                {
                    if (dir->no_of_elements < MAX_ELEMENTS_PAGE)
                    {
                        last_selected = dir->selected;
                        dir->selected = dir->no_of_elements-1;
                        updateDir(last_selected);
                    }
                    else
                    {
                        last_selected = dir->no_of_elements-1;
                        reply = REPLY_DIR_NEXT_PAGE;
                    }
                }
                break;

            case CH_CURS_LEFT:
                if (dir->no_of_elements)
                {
                    last_selected = 0;
                    reply = REPLY_DIR_PREV_PAGE;
                }
                break;

            // --- search
            case CH_INS:
            case CH_FIRE_UP:
                if (*dir->name != ' ')
                {
                    reply = search(c);
                }
                break;

            // --- clear search
            case CH_CLR:
                if (searchBuffer[0] && *dir->name != ' ')
                {
                    reply = search(c);
                }
                break;

            case CH_F1:
                help();
                break;

            case CH_FIRE_DOWN:
                if (searchBuffer[0] && *dir->name != ' ')
                {
                    reply = search(c);
                }
                else
                {
                    help();
                }
                break;

            case CH_F5:
                reply = REPLY_SETTINGS;
                break;

            case CH_FIRE_RIGHT:
                if (searchBuffer[0] && *dir->name != ' ')
                {
                    reply = search(c);
                }
                else
                {
                    reply = REPLY_SETTINGS;
                }
                break;

            case CH_F7:
                reply = REPLY_BASIC;
                break;

            case CH_F8:
                reply = REPLY_KILL;
                break;

            case CH_STOP:
                reply = REPLY_RESET;
                break;

            default:
                if (isSearchChar(c) && *dir->name != ' ')
                {
                    reply = search(c);
                }
                break;
        }
    }
}

static bool isSearchChar(uint8_t c)
{
    return (c >= 0x20 && c <= 0x5f) || (c >= 0xc1 && c <= 0xda);
}

static uint8_t search(uint8_t c)
{
    uint8_t cursor_pos, cursor_delay;
    bool changed = false;
    uint8_t i, last_selected = dir->selected;

    dir->selected++;
    printElement(last_selected);
    dir->selected = last_selected;

    textcolor(SELC);
    revers(1);
    memcpy(inputBuffer, searchBuffer, searchLen);

    for (i=searchLen; i<SEARCH_LENGTH; i++)
    {
        inputBuffer[i] = ' ';
    }
    inputBuffer[SEARCH_LENGTH] = 0;

    cursor_pos = searchLen < SEARCH_LENGTH ? searchLen : SEARCH_LENGTH;

    while (c != CH_ENTER)
    {
        if (c == CH_HOME)
        {
            cursor_pos = 0;
        }
        else if (c == CH_DEL || c == CH_FIRE_LEFT)
        {
            if (cursor_pos)
            {
                cursor_pos--;
            }
            else
            {
                break;
            }

            for (i=cursor_pos; i<SEARCH_LENGTH-1; i++)
            {
                inputBuffer[i] = inputBuffer[i+1];
            }
            inputBuffer[SEARCH_LENGTH-1] = ' ';
        }
        else if (c == CH_CURS_LEFT)
        {
            if (cursor_pos)
            {
                cursor_pos--;
            }
        }
        else if (c == CH_CLR || c == CH_FIRE_DOWN)
        {
            memset(inputBuffer, ' ', SEARCH_LENGTH);
            break;
        }
        else if (cursor_pos < SEARCH_LENGTH)
        {
            if (c == CH_INS || c == CH_FIRE_UP)
            {
                for (i=SEARCH_LENGTH-1; i>cursor_pos; i--)
                {
                    inputBuffer[i] = inputBuffer[i-1];
                }
                inputBuffer[cursor_pos] = ' ';
            }
            else if (c == CH_CURS_RIGHT)
            {
                cursor_pos++;
            }
            else if (c == CH_CURS_UP)
            {
                c = inputBuffer[cursor_pos] + 1;
                if (c < 0x2a)   // '*'
                {
                    c = 'a';
                }
                else if (c < 0x30)  // '0'
                {
                    c = '0';
                }
                else if (c > 0x39 && c < 0x41)  // '9' - 'a'
                {
                    c = ' ';
                }
                else if (c > 0x5a)  // 'z'
                {
                    c = '*';
                }

                inputBuffer[cursor_pos] = c;
            }
            else if (c == CH_CURS_DOWN)
            {
                c = inputBuffer[cursor_pos] - 1;
                if (c < 0x20)   // ' '
                {
                    c = '9';
                }
                else if (c < 0x2a)  // '*'
                {
                    c = 'z';
                }
                else if (c < 0x30)   // '0'
                {
                    c = '*';
                }
                else if (c > 0x39 && c < 0x41)  // '9' - 'a'
                {
                    c = ' ';
                }
                else if (c > 0x5a)  // 'z'
                {
                    c = ' ';
                }

                inputBuffer[cursor_pos] = c;
            }
            else if (isSearchChar(c))
            {
                inputBuffer[cursor_pos++] = c;
            }
        }

        sprintf(linebuffer, " Search: %s ", inputBuffer);
        cputsxy(0, 0, linebuffer);

        cursor_delay = 0;
        while (true)
        {
            if (cursor_delay == 0)
            {
                SCREEN_RAM[9 + cursor_pos] ^= 0x80;
                cursor_delay = 120;
            }
            cursor_delay--;

            if (keyHit())
            {
                c = cgetc();
                if (c != CH_CURS_UP && c != CH_CURS_DOWN)
                {
                    break;
                }
            }

            c = getJoy();
            if (c)
            {
                if (c == CH_FIRE_RIGHT)
                {
                    c = ' ';
                }
                break;
            }
        }
        revers(1);
    }

    for (i=SEARCH_LENGTH; i>0; i--) // remove trailing space
    {
        if (inputBuffer[i-1] == ' ')
        {
            inputBuffer[i-1] = 0;
        }
        else
        {
            break;
        }
    }
    searchLen = i;

    for (i=0; i<=searchLen; i++)
    {
        if (searchBuffer[i] != inputBuffer[i])
        {
            changed = true;
            searchBuffer[i] = inputBuffer[i];
        }
    }

    if (!changed)
    {
        showDir();
        waitRelease();
        return REPLY_OK;
    }

    kff_send_size_data(searchBuffer, searchLen);
    return REPLY_DIR;
}

/*
 * Line editor on the top line (CMD_EDIT_TEXT): the cartridge sends the text,
 * the edited one is sent back with REPLY_TEXT. RETURN confirms, RUN/STOP keeps
 * the old text, CLR empties the line.
 */
static uint8_t editText(void)
{
    static char undoBuffer[EDIT_TEXT_LENGTH+1];     // text for RUN/STOP
    uint8_t c, i, len, cursor_pos, cursor_delay;
    const char *text = kff_read_text();

    len = strlen(text);
    if (len > EDIT_TEXT_LENGTH)
    {
        len = EDIT_TEXT_LENGTH;
    }
    memset(editBuffer, ' ', EDIT_TEXT_LENGTH);
    memcpy(editBuffer, text, len);
    editBuffer[EDIT_TEXT_LENGTH] = 0;
    memcpy(undoBuffer, editBuffer, EDIT_TEXT_LENGTH + 1);

    cursor_pos = len;
    c = CH_NONE;
    waitRelease();

    while (true)
    {
        if (c == CH_ENTER)
        {
            break;
        }
        else if (c == CH_STOP)
        {
            memcpy(editBuffer, undoBuffer, EDIT_TEXT_LENGTH + 1);
            break;
        }
        else if (c == CH_HOME)
        {
            cursor_pos = 0;
        }
        else if (c == CH_CLR)
        {
            memset(editBuffer, ' ', EDIT_TEXT_LENGTH);
            cursor_pos = 0;
        }
        else if (c == CH_DEL)
        {
            if (cursor_pos)
            {
                cursor_pos--;
                for (i=cursor_pos; i<EDIT_TEXT_LENGTH-1; i++)
                {
                    editBuffer[i] = editBuffer[i+1];
                }
                editBuffer[EDIT_TEXT_LENGTH-1] = ' ';
            }
        }
        else if (c == CH_INS)
        {
            if (cursor_pos < EDIT_TEXT_LENGTH)
            {
                for (i=EDIT_TEXT_LENGTH-1; i>cursor_pos; i--)
                {
                    editBuffer[i] = editBuffer[i-1];
                }
                editBuffer[cursor_pos] = ' ';
            }
        }
        else if (c == CH_CURS_LEFT)
        {
            if (cursor_pos)
            {
                cursor_pos--;
            }
        }
        else if (c == CH_CURS_RIGHT)
        {
            if (cursor_pos < EDIT_TEXT_LENGTH)
            {
                cursor_pos++;
            }
        }
        else if (isSearchChar(c) && cursor_pos < EDIT_TEXT_LENGTH)
        {
            editBuffer[cursor_pos++] = c;
        }

        textcolor(SELC);
        revers(1);
        cputcxy(0, 0, ' ');
        cputs(editBuffer);
        cputc(' ');
        revers(0);

        cursor_delay = 0;
        while (!keyHit())
        {
            if (cursor_delay == 0)
            {
                SCREEN_RAM[1 + cursor_pos] ^= 0x80;
                cursor_delay = 120;
            }
            cursor_delay--;
        }
        c = cgetc();
    }

    for (len=EDIT_TEXT_LENGTH; len>0; len--)    // remove trailing spaces
    {
        if (editBuffer[len-1] != ' ')
        {
            break;
        }
    }

    kff_send_size_data(editBuffer, len);
    return REPLY_TEXT;
}

static void showDir(void)
{
    if (*dir->name == CLEAR_SEARCH)
    {
        searchLen = 0;
        searchBuffer[0] = 0;
    }

    if (searchBuffer[0] && *dir->name != ' ')
    {
        sprintf(linebuffer, " Search: %-30s ", searchBuffer);
    }
    else
    {
        sprintf(linebuffer, " %-38s ", dir->name+1);
    }

    textcolor(BACKC);
    revers(1);
    cputsxy(0, 0, linebuffer);

    revers(0);
    printDirPage();
}

static void help(void)
{
    uint8_t i, len = strlen(PROGRAM_NAME_VER);

    clearScreen();
    revers(0);
    textcolor(TEXTC);
    cputsxy(0, 0, programBar);
    textcolor(BACKC);
    gotoxy((SCREENW - len) / 2, 1);
    for (i=0; i<len; i++)
    {
        cputc(0xa3);
    }

    cputsxy(5, 2, "github.com/gtortone/GOCart.64");

    textcolor(TEXTC);
    cputsxy(0, 5, "<CRSR> or Joy       Change selection");
    cputsxy(0, 6, "<RETURN> or Fire    Run/Change Dir");
    cputsxy(0, 7, "<SHIFT+RETURN>      Program options");
    cputsxy(0, 8, "<HOME>              Root Dir");
    cputsxy(0, 9, "<DEL> or Fire left  Dir Up");
    cputsxy(0, 10, "<A-Z> or Fire up    Search");
    cputsxy(0, 11, "<F1> or Fire down   Help");

    cputsxy(0, 12, "<F5> or Fire right  Settings");
    cputsxy(0, 13, "<F7>                BASIC with REU");
    cputsxy(0, 14, "<F8>                BASIC");
    cputsxy(0, 15, "<RUN/STOP>          Reload SD card");

    cputsxy(0, 17, "Joystick in port 1 or 2");

    textcolor(BACKC);
    cputsxy(0, 19, "Based on Kung Fu Flash by Kim Jorgensen");

    textcolor(ERRORC);
    cputsxy(0, 21, "GOCART.64 IS PROVIDED WITH NO");
    cputsxy(0, 22, "WARRANTY OF ANY KIND.");
    textcolor(WARNC);
    cputsxy(0, 23, "USE IT AT YOUR OWN RISK!");

    gotoxy(0, 24);
    waitKey();
    updateScreen();
    waitRelease();
}

static void updateDir(uint8_t last_selected)
{
    printElement(last_selected);
    printElement(dir->selected);
}

static void printDirPage(void)
{
    uint8_t element_no = 0;

    for (;element_no < dir->no_of_elements; element_no++)
    {
        printElement(element_no);
    }

    // clear empty lines
    for (;element_no < DIRH; element_no++)
    {
        cputsxy(1, 1+element_no, "                                      ");
    }
}

// colors of the elements (ELEMENT_COLOR_* in the first character)
static const uint8_t elementColors[ELEMENT_COLOR_MASK + 1] =
{
    TEXTC, DIRC, PROGRAMC, OPENC, NONEC, TEXTC, TEXTC, TEXTC
};

static void printElement(uint8_t element_no)
{
    char *element;

    element = dir->elements[element_no];
    if (element_no == dir->selected)
    {
        // normal characters on the selection bar (raster interrupt)
        element++;
        textcolor(SELTXTC);
        selbar_row = 1 + element_no;
    }
    else
    {
        textcolor((*element & ELEMENT_KIND_MASK) == TEXT_ELEMENT ? WARNC :
                  elementColors[*element & ELEMENT_COLOR_MASK]);
        element++;
        if (selbar_row == 1 + element_no)
        {
            selbar_row = SELBAR_OFF;
        }
    }
    revers(0);

    cputsxy(1, 1+element_no, element);
    revers(0);
}

static void showMessage(const char *text, uint8_t color)
{
    clearScreen();

    revers(1);
    textcolor(BACKC);
    cputsxy(0, 0, "                                        ");
    cputsxy(0, BOTTOM, programBar);
    revers(0);

    textcolor(color);
    cputsxy(0, 3, text);

    cputs("\r\n\r\n\r\n");
}
