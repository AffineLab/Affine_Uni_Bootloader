#include "boot_updater.h"

#include <stddef.h>
#include <string.h>

#include "boot_crypto.h"
#include "boot_protocol.h"

#ifndef AFFINE_UPDATER_PER_CHIP
static bool same_ids(const boot_updater_identity_t *a, const boot_updater_identity_t *b)
{
    return a->target_id == b->target_id && a->board_id == b->board_id && a->layout_id == b->layout_id;
}
#endif

static boot_updater_result_t finish(const boot_updater_io_t *io, boot_updater_result_t result,
                                    boot_updater_outcome_t outcome)
{
    io->finish(io->context, outcome);
    return result;
}

static bool fingerprint(const boot_updater_io_t *io, uint32_t length, uint32_t crc,
                        const uint8_t sha[32])
{
    uint8_t unit[BOOT_UPDATER_UNIT];
    uint8_t digest[32];
    boot_sha256_context_t hash;
    uint32_t actual_crc = 0U;
    boot_sha256_init(&hash);
    for (uint32_t offset = 0U; offset < length; offset += sizeof(unit))
    {
        const uint32_t n = length - offset < sizeof(unit) ? length - offset : sizeof(unit);
        if (!io->read(io->context, offset, unit, n))
        {
            return false;
        }
        io->service(io->context);
        actual_crc = boot_crc32_update(actual_crc, unit, n);
        boot_sha256_update(&hash, unit, n);
    }
    boot_sha256_final(&hash, digest);
    return actual_crc == crc && memcmp(digest, sha, sizeof(digest)) == 0;
}

static bool same_unit(const boot_updater_io_t *io, const uint8_t *image, uint32_t offset)
{
    uint8_t unit[BOOT_UPDATER_UNIT];
#ifdef AFFINE_UPDATER_PER_CHIP
    uint8_t expected[BOOT_UPDATER_UNIT];
    memcpy(expected, image + offset, sizeof(expected));
    io->overlay(io->context, offset, expected);
    const uint8_t *source = expected;
#else
    const uint8_t *source = image + offset;
#endif
    io->service(io->context);
    return io->read(io->context, offset, unit, sizeof(unit)) &&
           memcmp(unit, source, sizeof(unit)) == 0;
}

static bool write_unit(const boot_updater_io_t *io, const uint8_t *image, uint32_t offset)
{
    /* One small staging buffer. Source is the updater's app-slot flash. */
    _Alignas(16) uint8_t unit[BOOT_UPDATER_UNIT];
    memcpy(unit, image + offset, sizeof(unit));
#ifdef AFFINE_UPDATER_PER_CHIP
    io->overlay(io->context, offset, unit);
#endif
    return io->program(io->context, offset, unit, sizeof(unit)) && same_unit(io, image, offset);
}

#ifdef AFFINE_UPDATER_PER_CHIP
static bool installed(const boot_updater_io_t *io, const boot_updater_header_t *h, const uint8_t *image)
{
    for (uint32_t offset = 0U; offset < h->boot_size; offset += BOOT_UPDATER_UNIT)
    {
        if (!same_unit(io, image, offset)) return false;
    }
    return true;
}
#else
#define installed(io, h, image) fingerprint(io, (h)->boot_size, (h)->image_crc32, (h)->image_sha256)
#endif

static bool write_erase_unit(const boot_updater_io_t *io, const uint8_t *image, uint32_t offset)
{
    for (uint32_t page = offset; page < offset + io->erase_size; page += BOOT_UPDATER_UNIT)
    {
        if (!write_unit(io, image, page))
        {
            return false;
        }
    }
    return true;
}

boot_updater_result_t boot_updater_run(const boot_updater_header_t *h, const uint8_t *image,
                                      const boot_updater_io_t *io)
{
    boot_updater_header_t copy = *h;
    copy.header_crc32 = 0U;
    if (h->magic != BOOT_UPDATER_MAGIC || h->version != BOOT_UPDATER_VERSION ||
        h->boot_size != io->boot_size || h->erase_size != io->erase_size ||
        h->boot_size == 0U || h->erase_size == 0U ||
        h->boot_size % h->erase_size != 0U || h->erase_size % BOOT_UPDATER_UNIT != 0U ||
        h->image_size == 0U || h->image_size > h->boot_size ||
        h->current_size > h->boot_size ||
        (h->current_size == 0U && (h->current_crc32 != 0U ||
         memcmp(h->current_sha256, (const uint8_t[32]){0}, 32U) != 0)) ||
        boot_crc32_update(0U, &copy, sizeof(copy)) != h->header_crc32)
    {
        return finish(io, BOOT_UPDATER_BAD_IMAGE, BOOT_UPDATER_UNTOUCHED);
    }
    boot_sha256_context_t hash;
    uint8_t digest[32];
    boot_sha256_init(&hash);
    uint32_t crc = 0U;
    for (uint32_t offset = 0U; offset < h->boot_size; offset += BOOT_UPDATER_UNIT)
    {
        io->service(io->context);
        crc = boot_crc32_update(crc, image + offset, BOOT_UPDATER_UNIT);
        boot_sha256_update(&hash, image + offset, BOOT_UPDATER_UNIT);
    }
    boot_sha256_final(&hash, digest);
    if (crc != h->image_crc32 || memcmp(digest, h->image_sha256, sizeof(digest)) != 0)
    {
        return finish(io, BOOT_UPDATER_BAD_IMAGE, BOOT_UPDATER_UNTOUCHED);
    }

    boot_updater_identity_t current;
#ifdef AFFINE_UPDATER_PER_CHIP
    bool keep_guard = false;
    if (!io->identity(io->context, &current) || !io->prepare(io, &current, h, image, &keep_guard))
    {
        return finish(io, BOOT_UPDATER_BAD_IDENTITY, BOOT_UPDATER_UNTOUCHED);
    }
#else
    if (!same_ids(&h->identity, &io->expected) ||
        !io->identity(io->context, &current) || !same_ids(&current, &io->expected))
    {
        return finish(io, BOOT_UPDATER_BAD_IDENTITY, BOOT_UPDATER_UNTOUCHED);
    }
    if (io->expected.variant == 0U || h->identity.variant != io->expected.variant ||
        current.variant != io->expected.variant)
    {
        return finish(io, BOOT_UPDATER_BAD_VARIANT, BOOT_UPDATER_UNTOUCHED);
    }
#endif
    if (installed(io, h, image))
    {
        return finish(io, BOOT_UPDATER_CURRENT, BOOT_UPDATER_VALID);
    }
    if (h->current_size != 0U && !fingerprint(io, h->current_size, h->current_crc32, h->current_sha256))
    {
        return finish(io, BOOT_UPDATER_UNKNOWN_CURRENT, BOOT_UPDATER_UNTOUCHED);
    }

#ifdef AFFINE_UPDATER_PER_CHIP
    if (keep_guard)
#else
#if defined(AFFINE_UPDATER_KEEP_GUARD)
    if (true)
#else
    if (false)
#endif
#endif
    {
        /* The only recovery path lives in this erase unit. Refuse before any
           mutation unless the replacement preserves the entire installed page. */
        for (uint32_t offset = 0U; offset < h->erase_size; offset += BOOT_UPDATER_UNIT)
        {
            if (!same_unit(io, image, offset))
            {
                return finish(io, BOOT_UPDATER_UNKNOWN_CURRENT, BOOT_UPDATER_UNTOUCHED);
            }
        }
    }
    else
    {
        /* Invalidate entry first, or install the complete recovery guard first. */
        if (!io->erase(io->context, 0U))
        {
            return finish(io, BOOT_UPDATER_IO_ERROR, BOOT_UPDATER_MAY_BE_DAMAGED);
        }
#if defined(AFFINE_UPDATER_GUARD_FIRST)
        if (!write_erase_unit(io, image, 0U))
        {
            return finish(io, BOOT_UPDATER_IO_ERROR, BOOT_UPDATER_MAY_BE_DAMAGED);
        }
#endif
    }
    uint32_t body_end = h->boot_size;
#ifdef AFFINE_UPDATER_PER_CHIP
    if (keep_guard)
    {
        /* Invalidate the old trailer before changing any other body page.
           Keep the new trailer erased until all the intervening pages verify. */
        body_end -= h->erase_size;
        if (!io->erase(io->context, body_end))
        {
            return finish(io, BOOT_UPDATER_IO_ERROR, BOOT_UPDATER_MAY_BE_DAMAGED);
        }
    }
#endif
    for (uint32_t offset = h->erase_size; offset < body_end; offset += h->erase_size)
    {
        if (!io->erase(io->context, offset) || !write_erase_unit(io, image, offset))
        {
            return finish(io, BOOT_UPDATER_IO_ERROR, BOOT_UPDATER_MAY_BE_DAMAGED);
        }
    }
#ifdef AFFINE_UPDATER_PER_CHIP
    if (keep_guard && !write_erase_unit(io, image, body_end))
    {
        return finish(io, BOOT_UPDATER_IO_ERROR, BOOT_UPDATER_MAY_BE_DAMAGED);
    }
#endif
    /* Recheck the complete body immediately before publishing any entry bytes. */
    for (uint32_t offset = h->erase_size; offset < h->boot_size; offset += BOOT_UPDATER_UNIT)
    {
        if (!same_unit(io, image, offset))
        {
            return finish(io, BOOT_UPDATER_IO_ERROR, BOOT_UPDATER_MAY_BE_DAMAGED);
        }
    }
#if defined(AFFINE_UPDATER_GUARD_FIRST) || defined(AFFINE_UPDATER_KEEP_GUARD)
    if (!installed(io, h, image))
#elif defined(AFFINE_UPDATER_PER_CHIP)
    if ((!keep_guard && !write_erase_unit(io, image, 0U)) || !installed(io, h, image))
#else
    if (!write_erase_unit(io, image, 0U) || !installed(io, h, image))
#endif
    {
        return finish(io, BOOT_UPDATER_IO_ERROR, BOOT_UPDATER_MAY_BE_DAMAGED);
    }
    return finish(io, BOOT_UPDATER_UPDATED, BOOT_UPDATER_VALID);
}
