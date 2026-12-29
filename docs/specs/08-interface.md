# 08 · Interface

This specification sets the desktop layout and visual scale. [ADR 0001](../adr/0001-conversation-first-interface.md) records the reasons. The values live in `apps/desktop/style.css`, except the color tokens, which `load_style` in `apps/desktop/gtk.c` defines for light and dark.

## Layout

| Region | Contents |
| --- | --- |
| Sidebar, 240 px | The sidebar toggle, then one row per bot with its portrait, name, a … while it works and its unread count, Bloody first. The open bot’s row is filled, more strongly than on hover, and its name is semibold. **New bot**, **Usage** and **Appearance** stay at the bottom. |
| Conversation | A message column up to 720 px wide, with the composer below. The header holds the bot’s name and its settings. It also holds the bot’s activity, once there is some. The sidebar toggle joins it when the sidebar is hidden. |
| Right pane | The open side thread with its own composer. Its header holds a back arrow, which closes the thread or returns to the thread it was opened from, the title and **Share result** when there is a result to share. A file preview or the bot’s activity takes its place while open. It starts at half the space it shares with the conversation, within the limits below. Dragging the line between them resizes it, and a double click on the line goes back to half. |

| Window width | Behavior |
| --- | --- |
| Over 1180 px | Sidebar, conversation and side thread fit together. |
| 640–1180 px | Opening a side thread hides the sidebar. The toggle brings it back. |
| Under 640 px | One region shows at a time, so there is nothing to resize. Closing a side thread returns to its parent. |

Beside a conversation, the sidebar is halfway between `ground` and `surface`, with a 1 px `surface` line at its edge. The same line separates the right pane. Neither side of it gets narrower than 400 px while the window has room for both. With less, they share it evenly, as far as their cards allow. The right pane gets no wider than 752 px, a full message column with its margins. When the sidebar fills the window it has neither.

## Window

- **Frame.** There is no separate title bar. Every header moves the window when dragged, maximizes it on a double click and opens the window menu on a right click. A press on a button in the header belongs to that button alone. Minimize, Maximize and Close sit in the header at the window’s edge, on the side and in the order the desktop sets. Minimize and Maximize join Close when the desktop leaves them out.
- **Maximizing and restoring.** The window keeps its old picture until the new size is laid out, then shows it complete in one frame. If the desktop doesn’t change the size within 100 ms, drawing goes on as before.
- **Opening.** The window appears once the workspace is loaded, usually within half a second, at its last size. After 1.5 seconds it opens anyway and says what it is waiting for. A second launch raises the open window.
- **Appearance.** A menu above its row offers Light, Dark and System. System follows the desktop’s color scheme while the window is open. Desktops that don’t report one use their GTK theme.
- **Preferences.** Appearance, size and the right pane’s width are in `$XDG_CONFIG_HOME/bloody/window.ini`. They belong to the computer, not to the workspace.

## Scale

| Property | Values |
| --- | --- |
| Spacing | 4, 8, 12, 16, 24 px |
| Typeface | Geist, with Geist Mono for commands. Both are built into the program, so nothing has to be installed. The license is in `apps/desktop/fonts/LICENSE`. |
| Type | 12 px for counts, 14 px for the interface, 16 px for messages and headings |
| Radius | 8 px for controls, 12 px for messages, the window and sheets |

| Color token | Light | Dark | Use |
| --- | --- | --- | --- |
| `ground` | `#fdfdfe` | `#19191a` | Window background |
| `surface` | `#ededf0` | `#2a2a2b` | Bot messages, the composer, requests for approval, output in Activity, sheets, dividers |
| `ink` | `#161617` | `#f3f3f4` | Text, primary buttons, selection, focus ring |
| `muted` | `#5c5c5f` | `#a9a9ab` | State and times |
| `accent` | `#cf1b36` | `#cf1b36` | The user’s messages, unread counts, the icon of a step that failed, a limit with 10% or less left |

Text on `accent` uses the lighter of `ground` and `ink`. Do not add tokens, gradients or shadows. The window’s own frame is the one exception.

## Components

Draw a fill or an outline only around a message, output or something the user can act on. Say state in words, once. Use an icon only in the places listed under **Icons**.

- **Message.** A bubble. The user’s are `accent`, at the right. A bot’s are `surface`, at the left.
- **Button.** The main action is filled. The others are words alone, with a fill on hover, a stronger one while pressed and the ring on focus.
- **Thread card.** An outlined button with the title and one line of state: what the bot is doing, a pending approval, a problem, who it waits for or the latest reply. Work for another bot shows that bot’s portrait. An unread count appears when the thread has news. The open thread’s card is filled like the open bot’s row.
- **File card.** One for each turn that changed files, above the reply. It shows the file’s name, or the number of files and their names. Several files open a sheet to choose from.
- **Schedule card.** Shows when it runs, or that it is running, paused, stopped, missed or interrupted. It opens a sheet with the task, its runs and its controls.
- **Portrait.** Bloody defaults to Imp. Each bot gets one of twelve sculpted Imps, shown at 32 px in conversations and the sidebar and 48 px in sheets. Hovering or pressing a portrait triggers its reaction. Dragging turns and stretches it without activating its button. It springs back on release. These effects follow GTK’s animation setting. The portrait button in **New bot** or in the bot’s settings opens all twelve. The choice applies everywhere the bot appears and doesn’t interrupt its work.
- **Exchange between bots.** The first message of each run has the speaker’s portrait. Cards line up with the words of the bot that asked.
- **Activity.** A terminal icon in the header, beside the bot’s settings, once a bot has run something or been given a decision. It opens a timeline with one group for each request, oldest first. The request is the heading, in semibold `ink`. Its steps follow in `muted`, along a line under the heading’s caret. The last line is `ink` and gives the start of the reply, or why there is none. File names, commands and addresses are in Geist Mono. A time shows only where it differs from the one above. Clicking a heading folds its group. Clicking a step that has output opens it in place.
- **Sheet.** A card up to 400 px wide over a dimmed window. One shows at a time. Escape or a click outside cancels.
- **New bot.** Asks for a portrait, a name, instructions, permissions and a model. Permissions start at **Approve for me** and the model at the open bot’s. **Full access** is confirmed before the bot is created.
- **Request for approval.** Requests that wait together appear one after another in the same place. One accepts an answer half a second after it appears, so a double click on the last can’t approve it unread.
- **Usage.** Has a section for each installed provider, headed by its logo and name. Each limit it reports has its name, how much is left in words and as a bar, and when it resets. Any credit balance comes last.
- **Composer.** Grows with its text up to 144 px, then scrolls.
- **Icons.** Five places have them. In a header or the composer, an icon is the whole button and its name is the tooltip. At the start of a sidebar action, it lines up with the portraits above. At the start of a file or schedule card, it stands where a thread’s portrait would and tells the kinds apart. In Activity, it tells the kinds of step apart, and a caret on each heading shows whether its group is folded. In Usage, a provider’s logo stands beside its name. Other rows, sheets and buttons with a name have none, and nothing else has an arrow to say it opens. Use Phosphor bold as symbolic icons so GTK recolors them. The license is in `apps/desktop/icons/LICENSE`. The provider logos are from Simple Icons, under CC0.
- **Ended work.** A turn that ends without a reply leaves one line in `muted` text at the left of the column, without a bubble, after the request it belongs to. Its text can be selected. It gives the outcome, then the reason. A partial reply keeps its bubble above the line. The same reason isn’t repeated below the conversation. A failed or interrupted turn counts as unread once, partial reply included. A stopped one doesn’t. [ADR 0005](../adr/0005-ended-work-leaves-a-line.md)
- **Unsent drafts.** Text left in a composer is there again when the conversation or the window is next opened, with the caret at its end. Each conversation has its own, side threads included. Sending or deleting the text clears it. Nothing else marks a conversation that has a draft.

| The turn | Its line |
| --- | --- |
| Failed | “Failed. Codex finished without a confirmed reply. Review activity before trying again.” |
| Was cut off partway through its reply | “Interrupted. Check the last action before trying again. The reply above is unfinished.” |
| Was refused by the provider | “Codex hit an account or usage limit. Check your allowance and try again when it resets.” |
| Was stopped by the user | “Stopped.” |
| Was stopped by the user after an action had started | “Stopped. Check the last action before trying again.” |
| Ran a schedule | The schedule’s title comes first: “Morning review failed.” |

## Pointer

| Over | Cursor |
| --- | --- |
| A button, card, radio button, check box or menu row that can be used | Hand |
| A text field, all the way to its edges, or a message whose text can be selected | Text |
| The line between the conversation and the right pane | Resize |
| Anything else, controls that can’t be used now included | Arrow |

## Motion

Motion shows where something came from or went. It never delays input: a control works from its first frame, and what is closing can’t be clicked. A change that arrives midway continues from where things are. Only position and opacity move, so no frame needs a new layout. Dragging the right pane’s edge is the exception: both sides are laid out again at each step, so the edge stays under the pointer.

| Change | Motion |
| --- | --- |
| A sheet opens or closes | The dimming fades and the card fades with an 8 px rise, 200 ms. Closing reverses it in 150 ms. A sheet that opens another swaps with it at once over the same dimming. |
| The sidebar or right pane opens or closes | It fades in from its own side over 24 px and the conversation glides to its new place, 200 ms. Closing, it fades back out toward that side in 150 ms while the conversation glides. |
| One right pane replaces another | They crossfade in place. The old one is gone in 150 ms. |
| A step or group in Activity opens or closes | What is below is carried down to uncover it, or back up to cover it. It takes 120–200 ms, longer for a longer way. |
| A step arrives in Activity | It fades in, 200 ms. |
| A message arrives | It fades in while the list above is carried up, 200 ms. |
| Work state, a request for approval or a recovery button appears | It fades in, 200 ms. A request also rises 8 px. |
| The theme changes | The old and new window crossfade, 200 ms. |
| The Appearance menu opens | It fades in, 150 ms. |
| A wheel notch | The view glides to its new place, 150 ms. Touchpads scroll directly. |
| Hover and press | The fill changes in 160 ms, or 100 ms for a press. An icon shrinks to 90% while pressed. |

- **Curve.** Movement uses `cubic-bezier(0.23, 1, 0.32, 1)`. Hover uses `ease`.
- **None.** Switching bots, sheets, panes and menus opened or closed from the keyboard, minimizing and maximizing, changing words and counts, the rows inside a sheet and the steps in Activity when it opens.
- **Reduced motion.** With the desktop’s animations off, every change is immediate.

## Keyboard

Everything works without a pointer. Use GTK’s own buttons, entries, radio buttons and check boxes, and give each a name.

- **Ring.** The focused control has a 2 px `ink` ring inside its edge. A filled button has a `ground` line inside the ring. For a text field, the ring is around the whole field. Clicking hides it.
- **Order.** Tab goes through the sidebar, the conversation and the right pane, window buttons included. It stops at controls and at the newest message. Up and Down go from there to earlier messages, whose text can then be selected and copied.
- **Scrolling.** An area with no controls in it is a stop only while it has more than it shows. Up and Down scroll it.
- **Sheets.** Tab and the arrow keys stay inside. Focus starts on the first field, the choice in use, or **Cancel** in a confirmation. It returns to the button that opened the sheet.
- **When a control goes away.** Focus moves to what replaced it: the other sidebar toggle, **Resume** for **Pause**, the next memory. Otherwise it moves to the composer of the same pane. `keep_focus` in `gtk.c` catches every other case.
- **Resizing.** The line before the right pane is a stop. Left and Right move it 24 px.
- **Panes.** Opening one moves focus into it. Closing it returns focus to the button that opened it, or to the composer.
