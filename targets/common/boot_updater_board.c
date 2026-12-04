#include "boot_updater_board.h"

#include <string.h>
#include "boot_target_ids.h"
#include "boot_legacy_identity.h"
#include "targets/stm32f072/guard_trailer.h"

#define G431_GUARD_STAMP 0x1D8U

static uint32_t word_at(const uint8_t *image, uint32_t offset)
{
    uint32_t word;
    memcpy(&word, image + offset, sizeof(word));
    return word;
}

static bool read_record(const boot_updater_io_t *io, boot_updater_board_t *board,
                        boot_target_config_t *layout, bool *valid)
{
    *valid = false;
    if (board->target->target_id != BOOT_TARGET_ID_STM32G431)
    {
        if (!io->read(io->context, board->record_offset, (uint8_t *)&board->record, sizeof(board->record)))
            return false;
        *valid = boot_board_apply(&board->record, board->peripheral, layout);
        return true;
    }

    /* The G431 record follows the linked guard. Its offset can move when a
       new guard is built, so locate the installed copy within page zero. */
    board->record.magic = 0U;
    for (uint32_t offset = G431_GUARD_STAMP + 16U; offset <= io->erase_size - sizeof(board->record); offset += 8U)
    {
        uint32_t prefix[2];
        if (!io->read(io->context, offset, (uint8_t *)prefix, sizeof(prefix))) return false;
        if (prefix[0] == BOOT_BOARD_RECORD_MAGIC &&
            prefix[1] == (BOOT_BOARD_RECORD_SIZE << 16U | BOOT_BOARD_RECORD_FORMAT))
        {
            if (*valid || !io->read(io->context, offset, (uint8_t *)&board->record, sizeof(board->record)) ||
                !boot_board_apply(&board->record, board->peripheral, layout)) return false;
            *valid = true;
        }
    }
    return true;
}

bool boot_updater_board_prepare(const boot_updater_io_t *io, const boot_updater_identity_t *installed,
                                const boot_updater_header_t *header, const uint8_t *image,
                                bool *keep_guard)
{
    boot_updater_board_t *board = io->context;
    const uint32_t target = board->target->target_id;
    boot_updater_identity_t mapped = *installed;
    if (mapped.target_id != target && !boot_legacy_translate(&mapped)) return false;
    const boot_updater_identity_t *current = &mapped;
    boot_target_config_t layout = *board->target;
    if (current->target_id != target || header->identity.target_id != target || io->boot_size <= io->erase_size ||
        header->identity.board_id != BOOT_ID_WILDCARD(target) || header->identity.layout_id != BOOT_ID_WILDCARD(target) ||
        header->identity.variant != board->peripheral ||
        io->erase_size < sizeof(board->record) || board->record_offset > io->erase_size - sizeof(board->record) ||
        board->record_offset % sizeof(uint32_t) != 0U ||
        header->image_size < board->record_offset + sizeof(board->record) ||
        word_at(image, board->record_offset) != BOOT_BOARD_RECORD_MAGIC ||
        word_at(image, board->record_offset + 8U) != target)
    {
        return false;
    }
    /* Packaged capsules cannot establish an existing Keychip trust root.
       Leave the bootloader intact regardless of the updater's own policy. */
    if (!boot_board_layout_enabled(target, current->layout_id, false)) return false;
    if (target == BOOT_TARGET_ID_CH32V203 && current->layout_id != board->target->flash_layout_id) return false;
    bool provisioned = board->read_otp && board->read_otp(&board->record) &&
                       boot_board_apply(&board->record, board->peripheral, &layout);
    if (!provisioned && !read_record(io, board, &layout, &provisioned)) return false;
    if (provisioned)
    {
        if (layout.flash_layout_id != current->layout_id ||
            (current->board_id != BOOT_BOARD_WILDCARD(target) && layout.board_id != current->board_id)) return false;
    }
    else if (board->record.magic == BOOT_BOARD_RECORD_MAGIC ||
             !boot_board_migrate(target, current->board_id, current->layout_id, current->variant,
                                 &board->record) ||
             !boot_board_apply(&board->record, board->peripheral, &layout))
    {
        return false;
    }
    if (target == BOOT_TARGET_ID_STM32F072)
    {
        uint32_t profile[2];
        if (!io->read(io->context, F072_GUARD_PROFILE_OFFSET, (uint8_t *)profile, sizeof(profile)) ||
            word_at(image, F072_GUARD_PROFILE_OFFSET) != F072_GUARD_PROFILE_MAGIC) return false;
        if (provisioned)
        {
            if (profile[0] != F072_GUARD_PROFILE_MAGIC ||
                (profile[1] != F072_GUARD_PROFILE_LITE && profile[1] != F072_GUARD_PROFILE_MONICA)) return false;
            /* Keep this page regardless of the record name. The engine
               compares every byte after overlay before the first erase. */
            *keep_guard = true;
            board->guard_profile = profile[1];
        }
        else
        {
            if (profile[0] == F072_GUARD_PROFILE_MAGIC || current->board_id != BOOT_BOARD_ID_MONICA_NFC) return false;
            board->guard_profile = F072_GUARD_PROFILE_MONICA;
        }
    }
    if (target == BOOT_TARGET_ID_STM32G431)
    {
        const uint32_t length = word_at(image, G431_GUARD_STAMP + 4U);
        if (header->image_size < G431_GUARD_STAMP + 16U || length == 0U || length % 4U != 0U ||
            length > header->image_size || word_at(image, G431_GUARD_STAMP) != 0x44524147U) return false;
        const uint32_t body = header->image_size - length;
        if (body < G431_GUARD_STAMP + 16U || body > board->record_offset) return false;
        uint32_t sum = 0U;
        for (uint32_t pos = body; pos < header->image_size; pos += 4U)
        {
            const uint32_t word = pos >= board->record_offset &&
                                  pos < board->record_offset + sizeof(board->record) ?
                word_at((const uint8_t *)&board->record, pos - board->record_offset) : word_at(image, pos);
            sum = ((sum << 5) | (sum >> 27)) ^ word;
            if (pos % BOOT_UPDATER_UNIT == 0U) io->service(io->context);
        }
        board->guard_sum = sum;
    }
    return true;
}

void boot_updater_board_overlay(void *context, uint32_t offset, uint8_t *unit)
{
    const boot_updater_board_t *board = context;
    const uint32_t begin = board->record_offset > offset ? board->record_offset : offset;
    const uint32_t end = board->record_offset + sizeof(board->record);
    const uint32_t unit_end = offset + BOOT_UPDATER_UNIT;
    const uint32_t limit = end < unit_end ? end : unit_end;
    if (begin < limit)
    {
        const uint8_t *record = (const uint8_t *)&board->record;
        memcpy(unit + begin - offset, record + begin - board->record_offset, limit - begin);
    }
    const uint32_t profile = F072_GUARD_PROFILE_OFFSET + 4U;
    if (board->target->target_id == BOOT_TARGET_ID_STM32F072 && profile >= offset && profile < unit_end)
    {
        memcpy(unit + profile - offset, &board->guard_profile, sizeof(board->guard_profile));
    }
    const uint32_t checksum = G431_GUARD_STAMP + 8U;
    if (board->target->target_id == BOOT_TARGET_ID_STM32G431 &&
        checksum >= offset && checksum < offset + BOOT_UPDATER_UNIT)
    {
        memcpy(unit + checksum - offset, &board->guard_sum, sizeof(board->guard_sum));
    }
}
