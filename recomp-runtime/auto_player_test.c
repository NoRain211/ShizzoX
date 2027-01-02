/* Synthetic guest memory; no retail data or generated code. */
#define RECOMP_FULL_PROGRAM
#include "auto_player.c"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

RecompRuntime recomp_runtime;
static uint8_t memory[RECOMP_XBOX_RAM_SIZE];
uint8_t *recomp_fast_ram;

uint8_t *recomp_memory(uint32_t address, size_t size)
{
    if (address > sizeof memory || size > sizeof memory - address) {
        fprintf(stderr, "auto player memory out of bounds: address=%u size=%zu\n", address, size);
        abort();
    }
    return memory + address;
}
uint32_t *recomp_memory_u32_checked(uint32_t address) { return (uint32_t *)recomp_memory(address, 4); }
uint16_t *recomp_memory_u16(uint32_t address) { return (uint16_t *)recomp_memory(address, 2); }
void recomp_guest_store(uint32_t address, const void *source, size_t size)
{
    memcpy(recomp_memory(address, size), source, size);
}
void recomp_fpu_context_save(RecompFpuContext *context) { (void)context; }
void recomp_fpu_context_restore(const RecompFpuContext *context) { (void)context; }

enum {
    TEST_STACK = 0x00600000u,
    TEST_POOL = 0x00700000u,
    TEST_UI = 0x00710000u,
    TEST_TEXT = 0x00720000u,
    TEST_PICKS_TOTAL = 2
};

static bool viewer;
bool recomp_viewer_menu_requested(void) { return viewer; }
static bool pool_out;
uint32_t recomp_kernel_allocate_pool(uint32_t size) { (void)size; return pool_out ? 0u : TEST_POOL; }

static uint32_t texts[10];
static unsigned text_count, rows_made, opened;
static uint32_t selected;
static jmp_buf fiber_left;
static unsigned ticks, resets;
static uint8_t humans_seen[2];

/* Stands in for the list routines and the fiber switch. */
bool recomp_dispatch(uint32_t address)
{
    const RecompRegisters *r = &recomp_runtime.registers;
    const uint32_t argument = *recomp_memory_u32(r->esp + 4u);

    switch (address) {
    case LIST_CREATE: text_count = 0; rows_made = r->ecx; break;
    case LIST_SELECT: selected = r->ecx; break;
    case LIST_ADD_TEXT: texts[text_count++] = argument; break;
    case LIST_OPEN: ++opened; break;
    case SWITCH_TO_FIBER:
        if (ticks == 2u) longjmp(fiber_left, 1);
        recomp_runtime.registers.esp += 8u;
        return true;
    default: break;
    }
    recomp_runtime.registers.ebx = 0u; /* spoiled; the wrapper restores it */
    return true;
}

static enum { NOTHING, CONFIRM, CANCEL, MOVE } button;

static void set_row(unsigned slot, uint16_t row)
{
    *recomp_memory_u16(LIST + slot * LIST_SIZE + 0x22u) = row;
    *recomp_memory_u16(LIST + slot * LIST_SIZE + 0x24u) = 0u;
    *recomp_memory_u16(LIST + slot * LIST_SIZE + 0x26u) = ROW_COUNT;
}

/* The generated update's part for one team, as its code reads. */
static unsigned team;
static unsigned picks_total = TEST_PICKS_TOTAL;
static void advance(void)
{
    if (byte(picks(team) + PICKS_DONE) + 1u < picks_total) {
        set_byte(picks(team) + PICKS_DONE, (uint8_t)(byte(picks(team) + PICKS_DONE) + 1u));
        set_byte(picks(team) + PICKS_SLOT, (uint8_t)(team + 2u));
        *recomp_memory_u32(picks(team) + PICKS_STEP) = 0u;
    } else {
        *recomp_memory_u32(picks(team) + PICKS_STEP) = STEP_DONE;
    }
}
void sub_000F6670(void)
{
    const unsigned slot = byte(picks(team) + PICKS_SLOT);
    uint32_t *step = recomp_memory_u32(picks(team) + PICKS_STEP);
    const uint8_t row = (uint8_t)list_row(slot);

    if (*step == STEP_SWIMSUIT && button == CONFIRM) {
        if (byte(choice(slot) + CHOICE_PERSON) == 0u) {
            *step = STEP_ATTITUDE;
            text_count = 3;
            rows_made = 3;
        } else {
            advance();
        }
    } else if (*step == STEP_ATTITUDE && button == CONFIRM) {
        advance();
        set_byte(LEVEL + slot * LEVEL_SIZE, 99u); /* read past the table for the last row */
    } else if (*step == STEP_ATTITUDE && button == CANCEL) {
        *step = 0u;
    } else if (*step == STEP_ATTITUDE && button == MOVE) {
        set_byte(choice(slot) + CHOICE_ATTITUDE, row);
    }
}
void sub_00014470(void) { ++resets; recomp_runtime.registers.esp += 4u; }
void sub_000146D0(void)
{
    ++ticks;
    humans_seen[0] = byte(TEAM_HUMAN);
    humans_seen[1] = byte(TEAM_HUMAN + TEAM_SIZE);
    recomp_runtime.registers.esp += 4u;
}

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "auto player line %d: %s\n", __LINE__, #c); return 1; } } while (0)

static void press(int which)
{
    button = which;
    recomp_auto_player_lookup_manual(CHARACTER_SELECT_UPDATE)();
}

/* One Player Exhibition on the port that plays this team. */
static void start(unsigned which)
{
    static const uint8_t levels[ATTITUDE_COUNT] = {0, 5, 9};

    memset(memory, 0, sizeof memory);
    team = which;
    viewer = false;
    picks_total = TEST_PICKS_TOTAL;
    opened = 0u;
    memcpy(recomp_memory(ATTITUDE_LEVELS, sizeof levels), levels, sizeof levels);
    for (unsigned i = 0; i < ATTITUDE_COUNT; ++i) {
        *recomp_memory_u16(ATTITUDE_STRINGS + i * 2u) = (uint16_t)(10u + i);
        *recomp_memory_u32(STRINGS + ((10u + i) * 3u + 1u) * 4u) = TEST_TEXT + i;
    }
    set_byte(LANGUAGE, 1u);
    *recomp_memory_u32(UI_ROOT) = TEST_UI;
    *recomp_memory_u32(TEST_UI + 0x10u) = TEST_UI + 0x20u;
    *recomp_memory_u32(TEST_UI + 0x28u) = TEST_UI + 0x40u;
    for (unsigned slot = 0; slot < 4u; ++slot) {
        set_byte(cpu(slot), slot != team);
        set_byte(LEVEL + slot * LEVEL_SIZE, 5u);
        set_byte(choice(slot) + CHOICE_ATTITUDE, ATTITUDE_USUAL);
    }
    set_byte(HUMAN + team, 1u);
    set_byte(choice(team) + CHOICE_PERSON, 1u);
    set_byte(picks(team) + PICKS_SLOT, (uint8_t)team);
    *recomp_memory_u32(picks(team) + PICKS_STEP) = STEP_SWIMSUIT;
    recomp_runtime.registers.esp = TEST_STACK;
    recomp_runtime.registers.ebx = 0x1234u;
}

int main(void)
{
    CHECK(recomp_auto_player_lookup_manual(0x1234u) == NULL);

    /* Without memory for the Player row there is no list, and she stays the
       player's. First, because the label is made once. */
    start(0);
    pool_out = true;
    press(CONFIRM);
    CHECK(opened == 0u && byte(picks(0) + PICKS_DONE) == 1u);
    CHECK(byte(cpu(0)) == 0u && byte(LEVEL) == 5u);
    CHECK(byte(choice(0) + CHOICE_PERSON) == 1u);
    pool_out = false;

    for (unsigned which = 0; which < 2u; ++which) {
        for (unsigned row = 0; row < ROW_COUNT; ++row) {
            static const uint8_t expected[ROW_COUNT] = {5, 0, 5, 9};

            start(which);
            press(NOTHING);
            CHECK(opened == 0u && byte(choice(which) + CHOICE_PERSON) == 1u);
            press(CONFIRM);
            /* Four rows, Player first and under the cursor. */
            CHECK(opened == 1u && rows_made == ROW_COUNT && text_count == ROW_COUNT);
            CHECK(strcmp((char *)recomp_memory(texts[0], 16u), "Player") == 0);
            CHECK(texts[1] == TEST_TEXT && texts[3] == TEST_TEXT + 2u);
            CHECK(selected == ROW_PLAYER);
            CHECK(byte(choice(which) + CHOICE_PERSON) == 1u);
            CHECK(recomp_runtime.registers.ebx == 0x1234u &&
                  recomp_runtime.registers.esp == TEST_STACK);
            /* Moving the cursor decides nothing. */
            set_row(which, (uint16_t)row);
            press(MOVE);
            CHECK(byte(choice(which) + CHOICE_ATTITUDE) == ATTITUDE_USUAL);
            CHECK(byte(cpu(which)) == 0u);
            press(CONFIRM);
            CHECK(byte(cpu(which)) == (row != ROW_PLAYER));
            CHECK(byte(LEVEL + which * LEVEL_SIZE) == expected[row]);
            CHECK(byte(HUMAN + which) == 1u);
            /* The partner's list is the game's own. */
            *recomp_memory_u32(picks(which) + PICKS_STEP) = STEP_SWIMSUIT;
            press(CONFIRM);
            CHECK(opened == 1u && rows_made == 3u);
            CHECK(byte(cpu(which + 2u)) == 1u);
        }
    }

    /* Picking again starts on what was picked, and Player gives her back. */
    start(0);
    press(CONFIRM);
    set_row(0, 3u);
    press(CONFIRM);
    set_byte(picks(0), 0u);
    set_byte(picks(0) + PICKS_DONE, 0u);
    set_byte(picks(0) + PICKS_SLOT, 0u);
    *recomp_memory_u32(picks(0) + PICKS_STEP) = STEP_SWIMSUIT;
    press(CONFIRM);
    CHECK(selected == 3u);
    press(CANCEL);
    CHECK(byte(cpu(0)) == 1u && byte(LEVEL) == 9u);
    *recomp_memory_u32(picks(0) + PICKS_STEP) = STEP_SWIMSUIT;
    press(CONFIRM);
    set_row(0, ROW_PLAYER);
    press(CONFIRM);
    CHECK(byte(cpu(0)) == 0u && byte(LEVEL) == 5u);

    /* A team with a single pick ends its picks instead of moving on. */
    start(0);
    picks_total = 1u;
    press(CONFIRM);
    set_row(0, 1u);
    press(CONFIRM);
    CHECK(byte(cpu(0)) == 1u && byte(LEVEL) == 0u);

    /* Two Players and the model viewer keep the game's own screen. */
    start(0);
    *recomp_memory_u32(SETUP_MODES) = 1u;
    press(CONFIRM);
    CHECK(opened == 0u && byte(picks(0) + PICKS_DONE) == 1u && byte(cpu(0)) == 0u);
    start(0);
    viewer = true;
    press(CONFIRM);
    CHECK(opened == 0u && byte(picks(0) + PICKS_DONE) == 1u);

    /* The team's person is hidden from the AI only when both girls are the
       CPU's, and only during the update. */
    for (unsigned automatic = 0; automatic < 2u; ++automatic) {
        start(1);
        set_byte(cpu(1), (uint8_t)automatic);
        set_byte(TEAM_HUMAN + TEAM_SIZE, 1u);
        ticks = 0u;
        resets = 0u;
        if (setjmp(fiber_left) == 0) {
            recomp_auto_player_lookup_manual(PLAYERS_FIBER)();
        }
        CHECK(resets == 1u && ticks == 2u);
        CHECK(humans_seen[0] == 0u && humans_seen[1] == !automatic);
        CHECK(byte(TEAM_HUMAN + TEAM_SIZE) == 1u);
        CHECK(*recomp_memory_u32(FIBER_SLOTS + 4u) == 1u);
    }
    puts("auto player: ok");
    return 0;
}
