# Auto play in Exhibition

In One Player Exhibition, the game's AI can play the player's own girl, the
way it already plays her partner and the two opponents.

## Behavior

Character select asks for a girl and a swimsuit, and for the CPU's girls an
attitude. After the player's own swimsuit it now shows that list too, with a
fourth row in front:

| Row | Who plays her | AI level |
|---|---|---|
| Player | The player, as before | not used |
| Unwilling | The CPU | 0 |
| Usual | The CPU | 5 |
| Confident | The CPU | 9 |

- The cursor starts on Player, so confirming straight through is the game as
  it was, with one more press.
- With an attitude picked, the CPU plays all four girls. The controller still
  pauses the match, skips scenes and answers the results menu.
- Picking Again after the match keeps the choice. Coming back to the player's
  pick starts the cursor on it. Starting Exhibition again starts from Player.
- The attitude names are the game's own and follow its language.
- Two Players, online play, vacations, the model viewer and the idle title's
  CPU Exhibition are not affected.

## Guest contract

Read from the executable, except where Checks says it was run.

| Address | Meaning |
|---|---|
| `0x9D9F6D`, `0x9D9F58` | Exhibition setup's cursor, and the table of modes it picks from: 0 One Player, 1 Two Players |
| `0x9DAA48 + team * 0x10` | Character select's picks: `+1` count, `+2` done, `+3` player being picked for, `+8` step (0 girl, 1 swimsuit, 2 attitude, 4 done) |
| `0x9DAA68 + n * 0xB8` | A player's choice: `+2` she is a person's, which skips the attitude, `+9` attitude 0 to 2 |
| `0x2A7A38` | AI level of each attitude: 0, 5, 9 |
| `0x410C5F + n * 0x50` | A player's AI level, 0 to 9, which picks a row of the AI's table at `0x3AEBD0` |
| `0x4D6FF0 + n * 0xBC` | A player's record: `+0` played by the CPU |
| `0x5DECE4 + n` | The player is a person's |
| `0x4D9658 + team * 9` | The team has a person |
| `0x5C57F8 + n * 0xD0` | The attitude list widget of each player |

`0x000146D0` updates the four players once a tick. It reads the pad for a
player whose CPU byte is 0 and runs the AI (`0x00011000`) for the others. The
AI also reads the team's person byte: when it is set, the AI plays as the
partner of a person and places only the partner. The camera and the score
read the same byte to find the player's side.

The attitude writes the CPU byte and the level. The person bytes are left
set, because the pause menu, the results menu and scene skipping use them to
find the controller. The team's byte reads 0 only during the players' update,
and only for a team whose two girls are both the CPU's.

The game clears the CPU byte of the player's own girl when Exhibition's setup
screen hands over to character select (`0x000F9390`), and assigns the
players again for a vacation or Two Players.

## Seams

- `recomp_lookup_manual` routes `0x000F6670`, character select's update, to a
  wrapper in `auto_player.c` that calls the generated update. It clears the
  choice's person byte around the call while the player picks a swimsuit, so
  the game opens its own attitude list, then makes the list again with four
  rows through the game's list routines (`0x0008D800`, `0x0008D650`,
  `0x0008D680`, `0x0008DAE0`, `0x0008D5C0`). The generated update still owns
  the screen.
- It routes `0x00014440`, the fiber that runs the players' update, to a
  hand-written copy of its loop, which calls the generated reset
  (`0x00014470`) and update (`0x000146D0`).

## Checks

`auto_player_test.c` runs every row for both teams, picking again, going
back, a team with one pick, Two Players, the model viewer and the fiber's
team byte on synthetic guest memory.

On Linux, the generated character select update was run from a debugger with
the supported executable loaded, a forced character select state and a
stand-in for the layout tables the game loads from its disc. The list had the
four rows in both languages, Down moved through them, each row left the CPU
byte and level above, going back left them alone, Two Players skipped the
list, and the game's own list for a CPU girl kept its three rows.

Played on Linux by a person: with Player they played her, with an attitude the
CPU did, and the attitude seemed to change how the match went. That is an
impression of play, not a measurement.

Not checked: Windows and macOS.
