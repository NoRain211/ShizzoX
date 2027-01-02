#include "auto_player.h"

#ifdef RECOMP_FULL_PROGRAM
#include "kernel_abi.h"
#include "viewer_menu_adapter.h"

#include <stdbool.h>

/* Auto play: in One Player Exhibition, the player's own girl can be played
   by the game's AI, the one that already plays her partner and opponents.

   Character select asks for a girl, then a swimsuit, and for the CPU's girls
   an attitude: Unwilling, Usual or Confident, which are AI levels 0, 5 and 9
   of 9. It skips the attitude for a girl whose choice is marked as a
   person's. While the player picks their own swimsuit, that mark is taken
   off for the length of the screen's update, so the game opens its own
   attitude list for her too, and the list is made again with a fourth row
   in front, Player. Player is where the cursor starts, and picking it
   changes nothing.

   An attitude marks the girl as played by the CPU in the player records.
   The bytes that say who is a person stay as they are: they give the
   controller to the pause menu, the results menu and the skipping of
   scenes, and the game reads the pad for a girl only when she is not the
   CPU's. Nothing else is kept: the mark lasts through Again and back to
   character select, and the game clears it whenever its setup screen, a
   vacation or an online match assigns the players.

   The AI also asks whether its team has a person in it. If so it plays only
   the partner and waits for the person's part. The camera and the score ask
   the same byte to know which side is the player's. So the byte reads 0
   only while the players' own update runs, for a team whose two girls are
   both the CPU's. */
enum {
    CHARACTER_SELECT_UPDATE = 0x000F6670u,
    /* The fiber that updates the four players once a tick. */
    PLAYERS_FIBER = 0x00014440u,
    FIBER_SLOTS = 0x005F2C38u,
    FIBER_SLOT_SIZE = 32,
    FIBER_CURRENT = 0x005F2E5Cu,
    FIBER_SCHEDULER = 0x005F2E58u,
    FIBER_WAITING = 0x10,
    SWITCH_TO_FIBER = 0x0018305Au,

    /* Exhibition setup's chosen entry: a cursor into a table of modes. */
    SETUP_CURSOR = 0x009D9F6Du,
    SETUP_MODES = 0x009D9F58u,
    MODE_ONE_PLAYER = 0,

    /* Character select's data block starts with a 16-byte record for each
       team's picks: +2 picks made, +3 the player being picked for and +8
       the step. */
    PICKS = 0x009DAA48u,
    PICKS_SIZE = 16,
    PICKS_DONE = 2,
    PICKS_SLOT = 3,
    PICKS_STEP = 8,
    STEP_SWIMSUIT = 1,
    STEP_ATTITUDE = 2,
    STEP_DONE = 4,
    /* The four players' choices: +2 she is a person's, +9 her attitude. */
    CHOICE = 0x009DAA68u,
    CHOICE_SIZE = 0xB8,
    CHOICE_PERSON = 2,
    CHOICE_ATTITUDE = 9,

    TEAM_COUNT = 2,
    SLOT_COUNT = 4,
    HUMAN = 0x005DECE4u,
    PLAYER = 0x004D6FF0u,
    PLAYER_SIZE = 0xBC,
    PLAYER_CPU = 0,
    TEAM_HUMAN = 0x004D9658u,
    TEAM_SIZE = 9,

    /* Each player's AI level, 0 to 9, and the levels of the attitudes. */
    LEVEL = 0x00410C5Fu,
    LEVEL_SIZE = 0x50,
    ATTITUDE_LEVELS = 0x002A7A38u,
    ATTITUDE_COUNT = 3,
    ATTITUDE_USUAL = 1,

    /* The list widgets, one a player: the cursor is (+0x24 + +0x22) modulo
       +0x26, signed words. */
    LIST = 0x005C57F8u,
    LIST_SIZE = 0xD0,
    LIST_CREATE = 0x0008D800u,
    LIST_SELECT = 0x0008D650u,
    LIST_SET_ROW = 0x0008D680u,
    LIST_ADD_TEXT = 0x0008DAE0u,
    LIST_OPEN = 0x0008D5C0u,
    LIST_ROW_WIDTH = 0x8C,
    LIST_ROW_HEIGHT = 0x28,
    LIST_OPEN_FRAMES = 0xF,
    /* The game's three rows start at y 0x10E; one more goes above them. */
    LIST_Y = 0x10E - LIST_ROW_HEIGHT,
    /* The columns' places: a table of x found through the UI's root. */
    UI_ROOT = 0x00317764u,
    COLUMN_LIST_X = 0x42,

    /* Text pointers, three a string, by language: Japanese, English. */
    LANGUAGE = 0x003A4C45u,
    STRINGS = 0x0031F7C8u,
    ATTITUDE_STRINGS = 0x002A7AF8u,

    ROW_PLAYER = 0,
    ROW_COUNT = 1 + ATTITUDE_COUNT
};

void sub_000F6670(void);
void sub_00014470(void);
void sub_000146D0(void);

/* Player in Shift-JIS katakana and in English, in the list's order of
   languages. */
static const char PLAYER_LABELS[2][16] = {
    "\x83\x76\x83\x8C\x83\x43\x83\x84\x81\x5B", "Player"
};
/* The guest copy of both labels; a pool block made once. */
static uint32_t labels;

static uint8_t byte(uint32_t address) { return *recomp_memory(address, 1u); }
static void set_byte(uint32_t address, uint8_t value) { *recomp_memory(address, 1u) = value; }

static uint32_t picks(unsigned team) { return PICKS + team * PICKS_SIZE; }
static uint32_t choice(unsigned slot) { return CHOICE + slot * CHOICE_SIZE; }
static uint32_t cpu(unsigned slot) { return PLAYER + slot * PLAYER_SIZE + PLAYER_CPU; }

/* Calls a guest routine with these registers and up to three stack
   arguments, and leaves every register as it was. */
static void call_guest(uint32_t address, uint32_t eax, uint32_t ecx, uint32_t edx,
    uint32_t edi, uint32_t a1, uint32_t a2, uint32_t a3)
{
    const RecompRegisters registers = recomp_runtime.registers;
    RecompFpuContext fpu;

    recomp_fpu_context_save(&fpu);
    recomp_runtime.registers.esp -= 16u;
    *recomp_memory_u32(recomp_runtime.registers.esp) = 0u;
    *recomp_memory_u32(recomp_runtime.registers.esp + 4u) = a1;
    *recomp_memory_u32(recomp_runtime.registers.esp + 8u) = a2;
    *recomp_memory_u32(recomp_runtime.registers.esp + 12u) = a3;
    recomp_runtime.registers.eax = eax;
    recomp_runtime.registers.ecx = ecx;
    recomp_runtime.registers.edx = edx;
    recomp_runtime.registers.edi = edi;
    (void)recomp_dispatch(address);
    recomp_runtime.registers = registers;
    recomp_fpu_context_restore(&fpu);
}

/* The team whose own girl the one player is picking now, or -1. The model
   viewer makes its own picks and never plays. */
static int own_pick(void)
{
    if (*recomp_memory_u32(SETUP_MODES + byte(SETUP_CURSOR) * 4u) != MODE_ONE_PLAYER ||
        recomp_viewer_menu_requested()) {
        return -1;
    }
    for (unsigned team = 0; team < TEAM_COUNT; ++team) {
        if (byte(HUMAN + team) == 1u && byte(picks(team) + PICKS_SLOT) == team &&
            byte(picks(team) + PICKS_DONE) == 0u) {
            return (int)team;
        }
    }
    return -1;
}

static uint32_t list_row(unsigned slot)
{
    const uint32_t list = LIST + slot * LIST_SIZE;
    const int count = (int16_t)*recomp_memory_u16(list + 0x26u);

    return count <= 0 ? 0u :
        (uint32_t)(((int16_t)*recomp_memory_u16(list + 0x24u) +
                    (int16_t)*recomp_memory_u16(list + 0x22u)) % count);
}

/* Player in this language, or 0 when the pool is out. */
static uint32_t player_label(uint8_t language)
{
    if (labels == 0u) {
        labels = recomp_kernel_allocate_pool(sizeof PLAYER_LABELS);
    }
    if (labels == 0u) {
        return 0u;
    }
    recomp_guest_store(labels, PLAYER_LABELS, sizeof PLAYER_LABELS);
    return labels + language * (uint32_t)sizeof PLAYER_LABELS[0];
}

/* Makes the attitude list the game just opened again, as the game makes it
   (0x000F71E0), with Player in front. */
static void add_player_row(unsigned slot, uint8_t language, uint32_t label)
{
    const uint32_t columns =
        *recomp_memory_u32(*recomp_memory_u32(*recomp_memory_u32(UI_ROOT) + 0x10u) + 8u);
    const uint32_t x = (uint32_t)((int16_t)*recomp_memory_u16(columns + slot * 4u + 4u) +
                                  COLUMN_LIST_X);
    const uint8_t attitude = byte(choice(slot) + CHOICE_ATTITUDE);
    const uint32_t row = byte(cpu(slot)) == 0u || attitude >= ATTITUDE_COUNT ?
        ROW_PLAYER : 1u + attitude;

    call_guest(LIST_CREATE, x, ROW_COUNT, slot, 0u, ROW_COUNT, LIST_Y, 0u);
    call_guest(LIST_SELECT, slot, row, 0u, 0u, 0u, 0u, 0u);
    call_guest(LIST_SET_ROW, slot, 0u, LIST_ROW_WIDTH, 0u, LIST_ROW_HEIGHT, 0u, 0u);
    call_guest(LIST_ADD_TEXT, slot, 0u, 0u, 0u, label, 0u, 0u);
    for (unsigned i = 0; i < ATTITUDE_COUNT; ++i) {
        const uint32_t string = *recomp_memory_u16(ATTITUDE_STRINGS + i * 2u);

        call_guest(LIST_ADD_TEXT, slot, 0u, 0u, 0u,
            *recomp_memory_u32(STRINGS + (string * 3u + language) * 4u), 0u, 0u);
    }
    call_guest(LIST_OPEN, slot, 0u, 0u, LIST_OPEN_FRAMES, 0u, 0u, 0u);
}

static void character_select_update(void)
{
    const int team = own_pick();
    const unsigned slot = (unsigned)team;
    uint32_t step, row;
    uint8_t person, attitude;

    if (team < 0) {
        sub_000F6670();
        return;
    }
    step = *recomp_memory_u32(picks(slot) + PICKS_STEP);
    person = byte(choice(slot) + CHOICE_PERSON);
    if (step == STEP_SWIMSUIT && person != 0u) {
        const uint8_t language = byte(LANGUAGE) > 1u ? 1u : byte(LANGUAGE);
        const uint32_t label = player_label(language);

        if (label == 0u) {
            sub_000F6670(); /* no Player row to offer, so no list: as before */
            return;
        }
        set_byte(choice(slot) + CHOICE_PERSON, 0u);
        sub_000F6670();
        set_byte(choice(slot) + CHOICE_PERSON, person);
        if (*recomp_memory_u32(picks(slot) + PICKS_STEP) == STEP_ATTITUDE) {
            add_player_row(slot, language, label);
        }
        return;
    }
    if (step != STEP_ATTITUDE) {
        sub_000F6670();
        return;
    }
    /* The game takes the row for the attitude, one too high here. */
    attitude = byte(choice(slot) + CHOICE_ATTITUDE);
    row = list_row(slot);
    sub_000F6670();
    set_byte(choice(slot) + CHOICE_ATTITUDE, attitude);
    if (byte(picks(slot) + PICKS_DONE) == 0u &&
        *recomp_memory_u32(picks(slot) + PICKS_STEP) != STEP_DONE) {
        return; /* still choosing, or back to the girls */
    }
    if (row == ROW_PLAYER) {
        set_byte(cpu(slot), 0u);
        attitude = ATTITUDE_USUAL; /* the level every player starts with */
    } else {
        set_byte(cpu(slot), 1u);
        attitude = (uint8_t)(row - 1u);
        set_byte(choice(slot) + CHOICE_ATTITUDE, attitude);
    }
    set_byte(LEVEL + slot * LEVEL_SIZE, byte(ATTITUDE_LEVELS + attitude));
}

static void update_players(void)
{
    uint8_t human[TEAM_COUNT];

    for (unsigned team = 0; team < TEAM_COUNT; ++team) {
        human[team] = byte(TEAM_HUMAN + team * TEAM_SIZE);
        if (human[team] == 1u && byte(cpu(team)) != 0u && byte(cpu(team + 2u)) != 0u) {
            set_byte(TEAM_HUMAN + team * TEAM_SIZE, 0u);
        }
    }
    recomp_runtime.registers.esp -= 4u;
    *recomp_memory_u32(recomp_runtime.registers.esp) = 0u;
    sub_000146D0();
    for (unsigned team = 0; team < TEAM_COUNT; ++team) {
        set_byte(TEAM_HUMAN + team * TEAM_SIZE, human[team]);
    }
}

/* 0x00014440: one reset, then an update a tick for as long as the match
   scene keeps the fiber. */
static void players_fiber(void)
{
    recomp_runtime.registers.esp -= 4u;
    *recomp_memory_u32(recomp_runtime.registers.esp) = 0u;
    sub_00014470();
    for (;;) {
        uint32_t fiber;

        update_players();
        fiber = FIBER_SLOTS + *recomp_memory_u32(FIBER_CURRENT) * FIBER_SLOT_SIZE;
        *recomp_memory_u32(fiber) &= ~(uint32_t)FIBER_WAITING;
        *recomp_memory_u32(fiber + 4u) = 1u;
        recomp_runtime.registers.esp -= 8u;
        *recomp_memory_u32(recomp_runtime.registers.esp + 4u) = *recomp_memory_u32(FIBER_SCHEDULER);
        *recomp_memory_u32(recomp_runtime.registers.esp) = 0u;
        (void)recomp_dispatch(SWITCH_TO_FIBER);
    }
}

RecompFunction recomp_auto_player_lookup_manual(uint32_t guest_address)
{
    switch (guest_address) {
    /* Calls the generated update, which still owns the screen. */
    case CHARACTER_SELECT_UPDATE: return character_select_update;
    /* Calls the generated reset (0x00014470) and update (0x000146D0). */
    case PLAYERS_FIBER: return players_fiber;
    default: return NULL;
    }
}
#else
RecompFunction recomp_auto_player_lookup_manual(uint32_t guest_address)
{
    (void)guest_address;
    return NULL;
}
#endif
