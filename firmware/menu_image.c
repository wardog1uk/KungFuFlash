/*
 * Copyright (c) 2019-2026 Kim Jørgensen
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
 * 2. Altered source versions must be plainly marked as such, and must not
 *    misrepresented as being the original software.
 * 3. This notice may not be removed or altered from any source distribution.
 */

static void sprint_u16_left(char *buffer, u16 val)
{
    u16 div = 10000;
    bool found = false;

    u8 ii = 0;
    for (u8 i=0; i<5; i++)
    {
        u8 d = (val / div) % 10;
        if (d || found || i==4)
        {
            found = true;
            buffer[ii++] = '0' + d;
        }
        else
        {
            buffer[4-i] = ' ';
        }

        div /= 10;
    }
}

static void d64_sanitize_filename(char *dest, const char *src)
{
    char c;
    while ((c = *src++) && c != (char)0xa0)
    {
        *dest++ = sanitize_char(c);
    }

    *dest = 0;
}

static void d64_sanitize_name_pad(char *dest, const char *src, u8 size)
{
    for (u8 i=0; i<size; i++)
    {
        char c = *src;
        if (c)
        {
            src++;
            *dest++ = sanitize_char(c);
        }
        else
        {
            *dest++ = ' ';
        }
    }
}

static void d64_format_diskname(char *buffer, const char *name, u8 name_len)
{
    // Star
    sprint(buffer, " *     ");
    buffer += 7;

    // Diskname
    d64_sanitize_name_pad(buffer, name, name_len);
    buffer += name_len;

    // Entry type
    const u8 entry_len = 27 - name_len;
    d64_sanitize_name_pad(buffer, "", entry_len);
    buffer += entry_len;
    sprint(buffer, "--- ");
}

static void d64_format_entry_type(char *buffer, u8 type)
{
    if (!(type & D64_FILE_NO_SPLAT))
    {
        *buffer++ = '*';   // to display really deleted files as "*DEL", $80 as " DEL"
    }
    else
    {
        *buffer++ = ' ';
    }

    strcpy(buffer, d64_types[type & 7]);
    buffer += 3;

    if (type & D64_FILE_LOCKED)
    {
        *buffer++ = '<';
    }
    else
    {
        *buffer++ = ' ';
    }
}

static void d64_format_entry(char *buffer, u16 blocks,
                             const char *filename, u8 type)
{
    // Blocks
    *buffer++ = ' ';
    sprint_u16_left(buffer, blocks);
    buffer += 5;
    *buffer++ = ' ';

    // Filename
    d64_sanitize_name_pad(buffer, filename, 16);
    buffer += 16;
    d64_sanitize_name_pad(buffer, "", 10);
    buffer += 10;

    // Entry type
    d64_format_entry_type(buffer, type);
}

static void image_close(IMAGE_STATE *state)
{
    file_close(state->is_t64 ? &state->t64_image.file : &state->d64_image.file);
}

static void image_rewind_dir(IMAGE_STATE *state)
{
    if (state->is_t64)
    {
        t64_rewind_dir(&state->t64_image);
    }
    else
    {
        d64_rewind_dir(&state->d64);
    }
}

static bool image_read_dir(IMAGE_STATE *state)
{
    if (state->is_t64)
    {
        return t64_read_dir(&state->t64_image);
    }

    state->d64_entry = d64_read_dir(&state->d64);
    return state->d64_entry != NULL;
}

static u8 image_send_page(IMAGE_STATE *state, u8 selected_element)
{
    u8 element;
    for (element=0; element<MAX_ELEMENTS_PAGE; element++)
    {
        if (element == 0 && state->page == 0)
        {
            sprint(scratch_buf, " ..                               DIR ");
        }
        else if (element == 1 && state->page == 0)
        {
            const char *name;
            u8 name_len;
            if (state->is_t64)
            {
                name = state->t64_image.header.user_description;
                name_len = 24;
            }
            else
            {
                name = d64_get_diskname(&state->d64);
                name_len = 23;
            }
            d64_format_diskname(scratch_buf, name, name_len);
        }
        else
        {
            if (!image_read_dir(state))
            {
                state->dir_end = true;
                send_page_end();
                break;
            }

            u16 blocks;
            const char *filename;
            u8 type;
            if (state->is_t64)
            {
                T64_ENTRY *entry = &state->t64_image.entry;
                u16 size = (entry->end_address - entry->start_address) + 2;
                blocks = (size / 254) + 1;
                filename = entry->filename;
                type = entry->file_type;
            }
            else
            {
                D64_DIR_ENTRY *entry = state->d64_entry;
                blocks = entry->blocks;
                filename = entry->filename;
                type = entry->type;
            }
            d64_format_entry(scratch_buf, blocks, filename, type);
        }

        if (element == selected_element)
        {
            scratch_buf[0] = SELECTED_ELEMENT;
        }

        c64_send_data(scratch_buf, ELEMENT_LENGTH);
    }

    return element;
}

static u8 d64_handle_delete_file(IMAGE_STATE *state, const char *file_name,
                                 D64_DIR_ENTRY *entry)
{
    sd_send_prg_message("Deleting file.");
    save_dat();

    if (!d64_delete_file(&state->d64, entry))
    {
        sd_send_warning_restart("Failed to delete file", file_name);
    }

    c64_interface_sync();
    return CMD_MENU;
}

static bool image_skip_to_page(IMAGE_STATE *state, u8 page)
{
    bool page_found = true;
    state->page = page;

    u16 skip = state->page * MAX_ELEMENTS_PAGE;
    for (u16 i=2; i<skip; i++)
    {
        if (!image_read_dir(state))
        {
            page_found = false;
            break;
        }
    }

    if (!page_found)
    {
        image_rewind_dir(state);
        state->page = 0;
    }

    return page_found;
}

static u8 image_dir(IMAGE_STATE *state)
{
    image_rewind_dir(state);
    format_path(scratch_buf, true);
    c64_send_data(scratch_buf, DIR_NAME_LENGTH);
    state->dir_end = false;

    // Search for last selected element
    u8 selected_element;
    if (dat_file.prg.element == ELEMENT_NOT_SELECTED)
    {
        state->page = 0;
        dat_file.prg.element = 0;
        selected_element = MAX_ELEMENTS_PAGE;
    }
    else
    {
        selected_element = dat_file.prg.element % MAX_ELEMENTS_PAGE;
        u8 page = dat_file.prg.element / MAX_ELEMENTS_PAGE;

        if (!image_skip_to_page(state, page))
        {
            dat_file.prg.element = 0;
            selected_element = MAX_ELEMENTS_PAGE;
        }
    }

    image_send_page(state, selected_element);
    return CMD_READ_DIR;
}

static u8 image_dir_up(IMAGE_STATE *state, bool root)
{
    dat_file.prg.element = ELEMENT_NOT_SELECTED;    // Do not auto open image again
    image_close(state);

    menu = &sd_menu;
    if (root)
    {
        return menu->dir_up(menu->state, root);
    }

    return menu->dir(menu->state);
}

static u8 image_next_page(IMAGE_STATE *state)
{
    if (!state->dir_end)
    {
        state->page++;
        if (!image_send_page(state, MAX_ELEMENTS_PAGE))
        {
            state->page--;
        }
    }
    else
    {
        send_page_end();
    }

    return CMD_READ_DIR_PAGE;
}

static u8 image_prev_page(IMAGE_STATE *state)
{
    if (state->page)
    {
        image_rewind_dir(state);
        state->dir_end = false;

        image_skip_to_page(state, state->page-1);
        image_send_page(state, MAX_ELEMENTS_PAGE);
    }
    else
    {
        send_page_end();
    }

    return CMD_READ_DIR_PAGE;
}

static u8 d64_mount_and_load(IMAGE_STATE *state, const char *name)
{
    basic_load(name);
    dat_file.disk.mode = DISK_MODE_D64;
    dat_file.boot_type = DAT_DISK;
    image_close(state);
    return CMD_WAIT_SYNC;
}

static u8 image_select(IMAGE_STATE *state, u8 flags, u8 element_no)
{
    u16 element = element_no + state->page * MAX_ELEMENTS_PAGE;

    dat_file.prg.element = element;
    dat_file.boot_type = DAT_NONE;
    dat_file.prg.name[0] = 0;

    if (element == 0)
    {
        if (flags & SELECT_FLAG_OPTIONS)
        {
            return handle_file_options("..", FILE_DIR_UP, element_no);
        }

        return image_dir_up(state, false);
    }

    if (element == 1)
    {
        if (flags & SELECT_FLAG_OPTIONS)
        {
            return handle_file_options("*",
                state->is_t64 ? FILE_T64_PRG : FILE_D64_STAR, element_no);
        }

        if (!state->is_t64 && !(flags & SELECT_FLAG_MOUNT))
        {
            return d64_mount_and_load(state, "*");
        }

        element = ELEMENT_NOT_SELECTED; // Find first PRG
    }

    image_rewind_dir(state);
    bool found = false;
    for (u16 i=2; i<=element; i++)
    {
        if (!(found = image_read_dir(state)))
        {
            break;
        }

        if (element == ELEMENT_NOT_SELECTED &&
            (state->is_t64 || d64_is_valid_prg(state->d64_entry)))
        {
            element = 1;
            break;
        }
    }

    if (!found)
    {
        // File not found
        if (element == 1 || element == ELEMENT_NOT_SELECTED)
        {
            dat_file.prg.element = 1;
            return handle_unsupported_ex("Not Found",
                "No PRG files were found in image", dat_file.file);
        }

        dat_file.prg.element = 0;
        return image_dir(state);
    }

    if (state->is_t64)
    {
        d64_sanitize_name_pad(dat_file.prg.name,
                              state->t64_image.entry.filename, 16);
    }
    else
    {
        d64_sanitize_filename(dat_file.prg.name, state->d64_entry->filename);
    }
    dat_file.prg.name[16] = 0;

    if (flags & SELECT_FLAG_OPTIONS)
    {
        return handle_file_options(dat_file.prg.name,
            state->is_t64 ? FILE_T64_PRG : FILE_D64_PRG, element_no);
    }

    if (!state->is_t64)
    {
        if (flags & SELECT_FLAG_DELETE)
        {
            return d64_handle_delete_file(state, dat_file.prg.name,
                                          state->d64_entry);
        }

        if (!(flags & SELECT_FLAG_MOUNT))
        {
            if (!d64_is_valid_prg(state->d64_entry))
            {
                return handle_unsupported(dat_file.prg.name);
            }

            return d64_mount_and_load(state, dat_file.prg.name);
        }

        dat_file.prg.size = d64_read_prg(&state->d64, state->d64_entry,
                                         dat_buffer, sizeof(dat_buffer));
    }
    else
    {
        dat_file.prg.size = t64_read_prg(&state->t64_image, dat_buffer,
                                         sizeof(dat_buffer));
    }

    if (!prg_size_valid(dat_file.prg.size))
    {
        return handle_unsupported(dat_file.prg.name);
    }

    dat_file.boot_type = DAT_PRG;
    image_close(state);
    return CMD_WAIT_SYNC;
}

static const MENU image_menu = {
    .state = &image_state,
    .dir = (u8 (*)(void *))image_dir,
    .dir_up = (u8 (*)(void *, bool))image_dir_up,
    .prev_page = (u8 (*)(void *))image_prev_page,
    .next_page = (u8 (*)(void *))image_next_page,
    .select = (u8 (*)(void *, u8, u8))image_select
};

static const MENU * image_menu_init(const char *file_name, bool is_t64)
{
    image_state.is_t64 = is_t64;
    bool opened;
    if (is_t64)
    {
        opened = t64_open(&image_state.t64_image, file_name);
    }
    else
    {
        opened = d64_open(&image_state.d64_image, file_name);
        image_state.d64.image = &image_state.d64_image;
    }

    if (!opened)
    {
        fail_to_read_sd();
    }

    return &image_menu;
}

static u8 t64_load_first(const char *file_name)
{
    image_state.page = 0;
    image_menu_init(file_name, true);

    return image_select(&image_state, 0, 1);
}
