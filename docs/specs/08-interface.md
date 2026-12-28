# 08 · Interface

This specification sets the desktop layout and visual scale. [ADR 0001](../adr/0001-conversation-first-interface.md) records the reasons. The values live in `apps/desktop/style.css`, except the color tokens, which `load_style` in `apps/desktop/gtk.c` defines for light and dark.

## Layout

| Region | Contents |
| --- | --- |
| Sidebar, 240 px | **Bots**, which hides the sidebar, then one row per bot with its portrait, name, a … while it works and its unread count, Bloody first. The open bot’s name is semibold. **New bot**, **Usage** and **Appearance** stay at the bottom. |
| Conversation | A message column up to 720 px wide, with the composer below. The header holds the bot’s name and its settings. **Bots** joins it when the sidebar is hidden. |
| Right pane | The open side thread with its own composer. Its header holds a back arrow, which closes the thread or returns to the thread it was opened from, the title and **Share result** when there is a result to share. A file preview or the bot’s activity takes its place while open. |

| Window width | Behavior |
| --- | --- |
| Over 1180 px | Sidebar, conversation and side thread fit together. |
| 640–1180 px | Opening a side thread hides the sidebar. **Bots** brings it back. |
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
| Radius | 8 px for controls and messages, 12 px for the window and sheets |

| Color token | Light | Dark | Use |
| --- | --- | --- | --- |
| `ground` | `#fdfdfe` | `#19191a` | Window background |
| `surface` | `#ededf0` | `#2a2a2b` | The user’s messages, the composer, requests for approval, sheets, dividers |
| `ink` | `#161617` | `#f3f3f4` | Text, primary buttons, selection, focus ring |
| `muted` | `#5c5c5f` | `#a9a9ab` | State and times |
| `accent` | `#cf1b36` | `#cf1b36` | Unread counts |

Text on `accent` uses the lighter of `ground` and `ink`. Do not add tokens, gradients or shadows. The window’s own frame is the one exception.

## Components

Draw a fill or an outline only around something the user can act on, or to tell the user’s words from a bot’s. Say state in words, once. Buttons use words. Only the window buttons and the back arrow are icons.

- **Message.** The user’s sit on `surface`, at the right. A bot’s are plain text.
- **Button.** The main action is filled. The others are words alone, with a fill on hover and the ring on focus.
- **Thread card.** An outlined button with the title and one line of state: what the bot is doing, a pending approval, a problem, who it waits for or the latest reply. Work for another bot shows that bot’s portrait. An unread count appears when the thread has news. The open thread’s card is filled.
- **File card.** One for each turn that changed files, above the reply. It shows the file’s name, or the number of files and their names. Several files open a sheet to choose from.
- **Schedule card.** Shows when it runs, or that it is running, paused, stopped, missed or interrupted. It opens a sheet with the task, its runs and its controls.
- **Portrait.** Bloody assigns one of twelve to each bot. Its button in **New bot** or in the bot’s settings opens all twelve. The choice applies everywhere the bot appears and doesn’t interrupt its work.
- **Exchange between bots.** The first message of each run has the speaker’s portrait. Cards line up with the words of the bot that asked.
- **Activity.** One button above the composer, once a bot has done something. It opens what the bot ran and what was decided.
- **Sheet.** A card up to 400 px wide over a dimmed window. One shows at a time. It opens and closes without animation. Escape or a click outside cancels.
- **Usage.** Has a section for each installed provider, with one line for each limit it reports, plus any credit balance.
- **Icons.** Use Phosphor bold as symbolic icons so GTK recolors them. The license is in `apps/desktop/icons/LICENSE`.

## Keyboard

Everything works without a pointer. Use GTK’s own buttons, entries, radio buttons and check boxes, and give each a name.

- **Ring.** The focused control has a 2 px `ink` ring inside its edge. A filled button has a `ground` line inside the ring. For a text field, the ring is around the whole field. Clicking hides it.
- **Order.** Tab goes through the sidebar, the conversation and the right pane, window buttons included. It stops at controls and at the newest message. Up and Down go from there to earlier messages, whose text can then be selected and copied.
- **Scrolling.** An area with no controls in it is a stop only while it has more than it shows. Up and Down scroll it.
- **Sheets.** Tab and the arrow keys stay inside. Focus starts on the first field, the choice in use, or **Cancel** in a confirmation. It returns to the button that opened the sheet.
- **When a control goes away.** Focus moves to what replaced it: the other **Bots** button, **Resume** for **Pause**, the next memory. Otherwise it moves to the composer of the same pane. `keep_focus` in `gtk.c` catches every other case.
- **Panes.** Opening one moves focus into it. Closing it returns focus to the button that opened it, or to the composer.
