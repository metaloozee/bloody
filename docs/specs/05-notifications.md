# 05 · Notifications

The background service sends notifications through the desktop’s own service, `org.freedesktop.Notifications` on the session bus. They reach the user with the window closed, minimised or behind another one. While the Bloody window has focus, unread counts in the window do that job.

| Event | Notification |
| --- | --- |
| A bot finishes its reply | The bot’s name and the reply. |
| Work fails, is interrupted or needs a fresh session | The bot’s name and the reason. |
| Scheduled work is missed | The bot and schedule, and when it was due. |
| A decision is pending in any thread | **… needs your approval** with the exact action. |

- **One piece of work, one notification.** An acknowledgment is skipped while a bot waits for work it started. An ended thread is skipped when its bot is about to report on it. Work the user stopped is skipped.
- **One per conversation.** A newer notification replaces an older one from the same conversation.
- **Opening one leads to its conversation.** A thread opens in the right pane beside its main conversation. Bloody uses the open window or starts a new one.
- **Notifications go away once dealt with.** Seeing the conversation or answering the request withdraws them.

The text is up to 400 bytes of the message itself, so it can appear on a lock screen. Use the desktop’s notification settings for Bloody to hide content or turn it off. `make install` adds the desktop entry those settings need. Without a notification service, Bloody carries on silently.
