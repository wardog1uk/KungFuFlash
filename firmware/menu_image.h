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

static const MENU * image_menu_init(const char *file_name, bool is_t64);
static u8 t64_load_first(const char *file_name);

typedef struct
{
    union
    {
        struct
        {
            D64_IMAGE d64_image;
            D64 d64;
            D64_DIR_ENTRY *d64_entry;
        };
        T64_IMAGE t64_image;
    };

    u8 page;
    bool dir_end;
    bool is_t64;
} IMAGE_STATE;

static IMAGE_STATE image_state;
