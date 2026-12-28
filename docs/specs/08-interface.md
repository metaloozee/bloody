# 08 · Interface

This specification sets the desktop layout and visual scale. [ADR 0001](../adr/0001-conversation-first-interface.md) records the reasons. The values live in `apps/desktop/style.css`, except the color tokens, which `load_style` in `apps/desktop/gtk.c` defines for light and dark.

## Layout

| Region | Contents |
| --- | --- |
| Sidebar, 240 px | The sidebar toggle, then one row per bot with its portrait, name, working dots and unread count, Bloody first. **New bot**, **Usage** and **Appearance** stay at the bottom. |
| Conversation | A message column up to 720 px wide, with the composer below. The header holds the bot’s name and its settings. The bot’s portrait and the sidebar toggle join it when the sidebar is hidden. |
| Right pane | The open side thread with its own composer. Its header holds a back arrow, which closes the thread or returns to the thread it was opened from, the title and **Share result** when there is a result to share. A file preview or the terminal takes its place while open. |

| Window width | Behavior |
| --- | --- |
| Over 1180 px | Sidebar, conversation and side thread fit together. |
| 640–1180 px | Opening a side thread hides the sidebar. The toggle brings it back. |
| Under 640 px | One region shows at a time. Closing a side thread returns to its parent. |

## Window

- **Frame.** There is no separate title bar. Every header moves the window when dragged, maximizes it on a double click and opens the window menu on a right click. The window buttons sit in the header at the window’s edge, on the side and in the order the desktop sets.
- **Opening.** The window appears once the workspace is loaded, usually within half a second, at its last size. After 1.5 seconds it opens anyway and says what it is waiting for. A second launch raises the open window.
- **Appearance.** A menu above its row offers Light, Dark and System. It opens and closes without animation. System follows the desktop’s color scheme while the window is open. Desktops that don’t report one use their GTK theme.
- **Preferences.** Appearance and size are in `$XDG_CONFIG_HOME/bloody/window.ini`. They belong to the computer, not to the workspace.

## Scale

| Property | Values |
| --- | --- |
| Spacing | 4, 8, 12, 16, 24 px |
| Typeface | Geist, with Geist Mono for commands. Both are built into the program, so nothing has to be installed. The license is in `apps/desktop/fonts/LICENSE`. |
| Type | 12 px for counts, 14 px for the interface, 16 px for messages and headings |
| Radius | 8 px for controls, 12 px for blocks and messages, 16 px for sheets |

| Color token | Light | Dark | Use |
| --- | --- | --- | --- |
| `ground` | `#fdfdfe` | `#19191a` | Window background |
| `surface` | `#ededf0` | `#2a2a2b` | Bot messages, controls, sheets, dividers |
| `ink` | `#161617` | `#f3f3f4` | Text, primary buttons, selection |
| `muted` | `#5c5c5f` | `#a9a9ab` | State and times |
| `accent` | `#cf1b36` | `#cf1b36` | The user’s messages, unread counts, low usage |

Text on `accent` uses the lighter of `ground` and `ink`. Do not add tokens, gradients or shadows. The window’s own frame is the one exception.

## Components

- **Thread card.** Shows the title and one line of state: working dots, a pending approval, a problem, who it waits for or the latest reply. Work for another bot shows that bot’s portrait. An unread count appears when the thread has news. The open thread’s card has an `ink` border.
- **Portrait.** Bloody assigns one of twelve to each bot. Clicking it in **New bot** or in the bot’s settings opens all twelve. The choice applies everywhere the bot appears and doesn’t interrupt its work.
- **File card.** One for each turn that changed files, above the reply. It shows the file’s name, or the number of files and their names. Several files open a sheet to choose from.
- **Schedule card.** Has a clock in place of a portrait and shows when it runs, or that it is paused, stopped, missed or interrupted. It opens a sheet with the task, its runs and its controls.
- **Exchange between bots.** The first message of each run has the speaker’s portrait. Cards line up with the words of the bot that asked.
- **Sheet.** A card up to 400 px wide over a dimmed window. One shows at a time. Escape or a click outside cancels. Confirmations focus **Cancel** first.
- **Usage.** Has a section for each installed provider, with the percentage left and reset time for each limit it reports, plus any credit balance. The bar turns `accent` at 10% or less, and the percentage is always written out.
- **Icons.** Use Phosphor bold as symbolic icons so GTK recolors them. The license is in `apps/desktop/icons/LICENSE`.
- **Progress.** Three pulsing dots mean work is in progress.
- **Keyboard focus.** An `ink` border marks the focused control during keyboard use. Clicking hides it.
