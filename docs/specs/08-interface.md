# 08 · Interface

This specification sets the desktop layout and visual scale. [ADR 0001](../adr/0001-conversation-first-interface.md) records the reasons. The values live in `apps/desktop/style.css`, except the color tokens, which `load_style` in `apps/desktop/gtk.c` defines for light and dark.

## Layout

| Region | Contents |
| --- | --- |
| Sidebar, 240 px | One row per bot with its portrait, name, working dots and unread count, Bloody first. **New bot** and **Usage** stay at the bottom. |
| Conversation | A message column up to 720 px wide, with the composer below. The header holds the sidebar toggle, the bot’s name and its settings. The bot’s portrait joins the name when the sidebar is hidden. |
| Right pane | The open side thread with its own composer. Its header holds close, or back when it was opened from another thread, the title and **Share result** when there is a result to share. |

| Window width | Behavior |
| --- | --- |
| Over 1180 px | Sidebar, conversation and side thread fit together. |
| 640–1180 px | Opening a side thread hides the sidebar. The toggle brings it back. |
| Under 640 px | One region shows at a time. Closing a side thread returns to its parent. |

## Scale

| Property | Values |
| --- | --- |
| Spacing | 4, 8, 12, 16, 24 px |
| Type | 12 px for counts, 14 px for the interface, 16 px for messages and headings |
| Radius | 8 px for controls, 12 px for blocks and messages, 16 px for sheets |

| Color token | Light | Dark | Use |
| --- | --- | --- | --- |
| `ground` | `#fdfdfe` | `#19191a` | Window background |
| `surface` | `#ededf0` | `#2a2a2b` | Bot messages, controls, sheets, dividers |
| `ink` | `#161617` | `#f3f3f4` | Text, primary buttons, selection |
| `muted` | `#5c5c5f` | `#a9a9ab` | State and times |
| `accent` | `#cf1b36` | `#cf1b36` | The user’s messages, unread counts, low usage |

Text on `accent` uses the lighter of `ground` and `ink`. Do not add tokens, gradients or shadows.

## Components

- **Thread card.** Shows the title and one line of state: working dots, a pending approval, a problem, who it waits for or the latest reply. Work for another bot shows that bot’s portrait. An unread count appears when the thread has news. The open thread’s card has an `ink` border.
- **Portrait.** Bloody assigns one of twelve to each bot. Clicking it in **New bot** or in the bot’s settings opens all twelve. The choice applies everywhere the bot appears and doesn’t interrupt its work.
- **Schedule card.** Has a clock in place of a portrait and shows when it runs, or that it is paused, stopped, missed or interrupted. It opens a sheet with the task, its runs and its controls.
- **Exchange between bots.** The first message of each run has the speaker’s portrait. Cards line up with the words of the bot that asked.
- **Sheet.** A card up to 400 px wide over a dimmed window. One shows at a time. Escape or a click outside cancels. Confirmations focus **Cancel** first.
- **Usage.** Shows the percentage left and reset time for each limit Codex reports, plus any credit balance. The bar turns `accent` at 10% or less, and the percentage is always written out.
- **Icons.** Use Phosphor bold as symbolic icons so GTK recolors them. The license is in `apps/desktop/icons/LICENSE`.
- **Progress.** Three pulsing dots mean work is in progress.
- **Keyboard focus.** An `ink` border marks the focused control during keyboard use. Clicking hides it.
