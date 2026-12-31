# 08 · Interface

This specification sets the desktop layout and visual scale. [ADR 0001](../adr/0001-conversation-first-interface.md) records the reasons, and [ADR 0006](../adr/0006-native-blood-interface.md) the toolkit. The color tokens and type sizes live in `apps/desktop/theme.blood`.

## Layout

| Region | Contents |
| --- | --- |
| Sidebar, 96 px | The sidebar toggle, then one portrait per bot, Bloody first and larger than the rest. The open bot has a round fill behind it. The others have none, except a fainter one on hover. A bot’s unread count sits at its top right and three dots at its bottom right while it works. Both are cut out of what is behind them. Its name is the tooltip. **New bot**, **Tools**, **Usage** and **Appearance** are icons at the bottom. |
| Conversation | A message column up to 720 px wide, with the composer below. The header is 88 px tall. The bot’s portrait is in its center, without a frame, with the name on an `ink` pill across its chin. It opens the bot’s settings. The header also holds a settings button and the bot’s activity, once there is some. The sidebar toggle joins it when the sidebar is hidden. A problem with the local service is stated above the composer. |
| Right pane | The open side thread with its own composer. Its header holds a back arrow, which closes the thread or returns to the thread it was opened from, the title and **Share result** when there is a result to share. A file preview or the bot’s activity takes its place while open. It starts at half the space it shares with the conversation, within the limits below. Dragging the line between them resizes it, and a double click on the line goes back to half. |

| Window width | Behavior |
| --- | --- |
| Over 1180 px | Sidebar, conversation and side thread fit together. |
| 640–1180 px | Opening a side thread hides the sidebar. The toggle brings it back. |
| Under 640 px | One region shows at a time, so there is nothing to resize. Closing a side thread returns to its parent. |

Beside a conversation, the sidebar is halfway between `ground` and `surface`, with a 1 px `surface` line at its edge. The same line separates the right pane. Neither side of it gets narrower than 400 px while the window has room for both. With less, they share it evenly, as far as their cards allow. The right pane gets no wider than 752 px, a full message column with its margins. When the sidebar fills the window it has neither.

## Window

- **Frame.** A desktop that draws title bars, as X11 and KDE do, draws Bloody’s. On Wayland desktops that don’t, as on WSLg and GNOME, there is no separate title bar. Every header moves the window when dragged, maximizes it on a double click and opens the desktop’s window menu, if it has one, on a right click. A press on a button in the header belongs to that button alone. Minimize, Maximize and Close sit in the rightmost header. A 1 px line outlines the window, and its edges and corners resize it. An open sheet covers the header.
- **Opening.** The window opens at its last size and fills in when the workspace is loaded. A second launch raises the open window.
- **Appearance.** A menu above its button offers Light, Dark and System. System follows the desktop’s color scheme while the window is open. Desktops that don’t report one get Light.
- **Preferences.** Appearance, size, the right pane’s width and, where Bloody draws the frame, whether the window was maximized are in `$XDG_CONFIG_HOME/bloody/window.ini`. They belong to the computer, not to the workspace.

## Scale

| Property | Values |
| --- | --- |
| Spacing | 4, 8, 12, 16, 24 px |
| Typeface | Geist, with Geist Mono for commands. Both are built into the program, so nothing has to be installed. Scripts that Geist lacks use the system’s fonts. The license is in `apps/desktop/fonts/LICENSE`. |
| Type | 12 px for counts, 14 px for the interface, 16 px for messages and headings |
| Radius | 8 px for controls, 12 px for messages, sheets and the name in a header. The fills behind portraits in the sidebar are round. |

| Color token | Light | Dark | Use |
| --- | --- | --- | --- |
| `ground` | `#fdfdfe` | `#19191a` | Window background |
| `surface` | `#ededf0` | `#2a2a2b` | Bot messages, the composer, requests for approval, output in Activity, sheets, dividers |
| `ink` | `#161617` | `#f3f3f4` | Text, primary buttons, selection, focus ring |
| `muted` | `#5c5c5f` | `#a9a9ab` | State and times |
| `accent` | `#cf1b36` | `#cf1b36` | The user’s messages, unread counts, the icon of a step that failed, a limit with 10% or less left |

Text on `accent` uses the lighter of `ground` and `ink`. Do not add tokens or shadows. The only gradient is the fade at the edges of a conversation.

Charts have five more colors, always in this order, so the first series is blue in every chart. They mark data and nothing else. None is red, which belongs to the user’s messages and to failures.

| | 1 | 2 | 3 | 4 | 5 |
| --- | --- | --- | --- | --- | --- |
| Light | `#257de0` | `#f47230` | `#00b894` | `#f2a600` | `#6a4ce2` |
| Dark | `#338ced` | `#e76624` | `#00a888` | `#d28e05` | `#9887ef` |

Words and numbers in a chart are `ink` or `muted`, never the color of a series.

## Components

Draw a fill or an outline only around a message, output or something the user can act on. Say state in words, once. Use an icon only in the places listed under **Icons**.

- **Message.** A bubble. The user’s are `accent`, at the right. A bot’s are `surface`, at the left.
- **Conversation edges.** Messages fade into `ground` over the last 32 px before the header and the composer. An edge fades only while something is hidden past it, more strongly the more is hidden up to 32 px, so the first and last messages are never dimmed. The list of bots fades into the sidebar in the same way.
- **Jump to latest.** A down arrow over the conversation, centered 8 px above the composer. It shows once more than half a view is hidden below, and goes as soon as it is used or the end is near.
- **Reply.** A bot’s message shows Markdown and blocks drawn from OpenUI Lang: tables, figures, bar and line charts, shares, progress and diagrams. They sit in the bubble without frames of their own, and a bubble that has one is as wide as a message can be. Only code has a fill, `ground`, with **Copy** in its corner, which reads **Copied** for 1.5 seconds. A chart gives its values as words too, and one that can’t be drawn truthfully, such as one with more than five series, becomes a table. A line that can’t be read costs only its own block, which says so. All of the text can be selected and copied.
- **Suggestions.** Outlined buttons under the bubble with what the user may want to say next. They belong to the latest reply and appear once it is finished. A click sends the button’s message. Its button stays filled and the others turn `muted` until the message appears, and then all of them go. A tooltip shows the message when it says more than the button.
- **Button.** The main action is filled. The others are words alone, with a fill on hover, a stronger one while pressed and the ring on focus.
- **Thread card.** An outlined button with the title and one line of state: what the bot is doing, a pending approval, a problem, who it waits for or the latest reply. Work for another bot shows that bot’s portrait. An unread count appears when the thread has news. The open thread’s card is filled, more strongly than on hover.
- **File card.** One for each turn that changed files, above the reply. It shows the file’s name, or the number of files and their names. Several files open a sheet to choose from.
- **Schedule card.** Shows when it runs, or that it is running, paused, stopped, missed or interrupted. It opens a sheet with the task, its runs and its controls.
- **Portrait.** Bloody defaults to Imp. Each bot gets one of twelve sculpted Imps, shown at 32 px in conversations, 48 px in sheets and the sidebar, and 64 px in the header and for Bloody in the sidebar. Hovering or pressing a portrait triggers its reaction. The one in the header also looks toward the pointer while it is in that header, and faces forward when it leaves. Dragging turns and stretches it without activating its button. It springs back on release. These effects follow the desktop’s animation setting. The portrait button in **New bot** or in the bot’s settings opens all twelve. The choice applies everywhere the bot appears and doesn’t interrupt its work.
- **Exchange between bots.** The first message of each run has the speaker’s portrait. Cards line up with the words of the bot that asked.
- **Activity.** A terminal icon in the header, beside the bot’s settings, once a bot has run something or been given a decision. It opens a timeline with one group for each request, oldest first. The request is the heading, in semibold `ink`. Its steps follow in `muted`, along a line under the heading’s caret. The last line is `ink` and gives the start of the reply, or why there is none. File names, commands and addresses are in Geist Mono. A time shows only where it differs from the one above. Clicking a heading folds its group. Clicking a step that has output opens it in place.
- **Sheet.** A card up to 400 px wide over a dimmed window. One shows at a time. Escape or a click outside cancels. When part of it is hidden, its scroll bar always shows.
- **New bot.** Asks for a portrait, a name, instructions, permissions and a model. Permissions start at **Approve for me** and the model at the open bot’s. **Full access** is confirmed before the bot is created.
- **Request for approval.** Requests that wait together appear one after another in the same place. One accepts an answer half a second after it appears, so a double click on the last can’t approve it unread.
- **Usage.** Has a section for each installed provider, headed by its logo and name. Each limit it reports has its name, how much is left in words and as a bar, and when it resets. Any credit balance comes last.
- **Composer.** Grows with its text up to 144 px, then scrolls.
- **Tools.** Lists the MCP servers with their state in words, then those found in Claude’s and Codex’s own settings. A server that needs a sign-in has the button in its row. Each row has the name, its state beneath and any action at the right, where all actions line up. An open server has the action for its state beside it: **Sign in**, **Open again** or **Check again**. If a conversation’s last turn went without a server, a card above the composer says so and offers **Sign in** or **Details**. When it went without several, one card names them and offers **Open Tools**.
- **Icons.** Four places have them. In a header, the sidebar, the composer or **Jump to latest**, an icon is the whole button and its name is the tooltip. A tooltip shows after half a second, or at once within 300 ms of another one. A tooltip in the sidebar opens to the right, so it never covers the next bot. At the start of a file or schedule card, it stands where a thread’s portrait would and tells the kinds apart. In Activity, it tells the kinds of step apart, and a caret on each heading shows whether its group is folded. In Usage, a provider’s logo stands beside its name. In the server form, a cross removes a variable. Other rows, sheets and buttons with a name have none, and nothing else has an arrow to say it opens. Use Phosphor bold in one color, which the window replaces with a token. The license is in `apps/desktop/icons/LICENSE`. The provider logos are from Simple Icons, under CC0.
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
| A button, card, link, radio button, check box or menu row that can be used | Hand |
| A text field, all the way to its edges, or a message whose text can be selected | Text |
| The line between the conversation and the right pane | Resize |
| Anything else, controls that can’t be used now included | Arrow |

## Motion

Motion shows where something came from or went. It never delays input: a control works from its first frame, and what is closing can’t be clicked. A change that arrives midway continues from where things are. Position and opacity move, and nothing needs a new layout, except where a pane’s edge moves. There the conversation is laid out again at each step, so its messages and title stay in the space it has.

| Change | Motion |
| --- | --- |
| A sheet opens or closes | The dimming fades and the card fades with an 8 px rise, 200 ms. Closing reverses it in 150 ms. A sheet that opens another swaps with it at once over the same dimming. |
| The sidebar or right pane opens or closes | The edge between it and the conversation slides, 320 ms to open and 260 ms to close. The pane itself stays in place and is uncovered or covered. When one opens as the other closes, both edges move together. The window’s buttons don’t move with either, and the sidebar toggle only moves between the middle of the sidebar and the corner. A conversation that is scrolled up keeps its place. |
| One right pane replaces another | They crossfade in place. The old one is gone in 150 ms. |
| A step in Activity opens | Its output fades in, 200 ms. |
| A message arrives | It fades in while the list above is carried up, 200 ms. |
| A block of a reply is complete while the reply is still being written | The block alone fades in, 200 ms. Until then one … stands in its place, in a bubble that already has its full width. |
| A reply is finished | Its suggestions fade in together, 200 ms. The bubble and its blocks don’t repeat their entrance. |
| Work state, a request for approval or a recovery button appears | It fades in, 200 ms. A request also rises 8 px. |
| The Appearance menu opens | It fades in, 150 ms. |
| The wheel, a touchpad or **Jump to latest** scrolls | The view is pulled to its new place and settles in about 200 ms. More scrolling on the way moves the goal and keeps the speed, so it never stops or starts over. |
| A reply being written gets longer | The view follows its end in the same way. Scrolling up at all lets go, and coming within 24 px of the end takes hold again. |
| **Jump to latest** appears | It fades in, 200 ms. |
| Hover and press | The fill changes in 160 ms, or 100 ms for a press. An icon shrinks to 90% while pressed. |

- **Curve.** Movement uses `cubic-bezier(0.23, 1, 0.32, 1)`, and the edge of a pane `cubic-bezier(0.32, 0.72, 0, 1)`. Hover uses `ease`.
- **None.** Switching bots, sheets, panes and menus opened or closed from the keyboard, resizing, minimizing and maximizing the window, changing words and counts, a chart’s tooltip and the line that follows the pointer, suggestions that go away, the rows inside a sheet and the steps in Activity when it opens.
- **Reduced motion.** With the desktop’s animations off, or when the processor draws the window because no graphics driver can, every change is immediate.

## Keyboard

Everything works without a pointer. Give every control a name. `pkg/ui` can’t pass the names to a screen reader on Linux yet.

- **Ring.** The focused control has a 2 px `ink` ring inside its edge. A filled button has a `ground` line inside the ring. For a text field, the ring is around the whole field. Clicking hides it.
- **Order.** Tab goes through the sidebar, the conversation and the right pane. It stops at controls and at each area that has more than it shows.
- **Scrolling.** Up, Down, Page Up, Page Down, Home and End scroll the area with focus. Message text is selected with the pointer.
- **Sheets.** Tab stays inside, and a control below or above what a list shows is scrolled into view. The heading and the buttons at the bottom don’t scroll. Focus starts on the first field, the choice in use, or **Cancel** in a confirmation. It returns to the button that opened the sheet.
- **When a control goes away.** Focus moves to the other sidebar toggle when that replaced it. Otherwise it moves to the open sheet’s first control, or to the composer.
- **Resizing.** The line before the right pane is a stop. Left and Right move it 24 px.
- **Panes.** Opening one moves focus into it. Closing it returns focus to the button that opened it, or to the composer.
