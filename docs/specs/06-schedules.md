# 06 · Schedules

Ask a bot for recurring work in its main conversation. The bot creates a schedule and its card appears there. Open the card, or **Settings → Schedules**, to read the task, see past runs and pause, resume, stop or run it.

A schedule has a title, a self-contained task, a local time and one or more weekdays. Each bot can have 16 that aren’t stopped, and Bloody keeps the last 20 runs of each. Stopping is permanent. To change a task or a time, the bot stops the schedule and makes a new one.

## Runs

When a time comes, the bot starts a turn in the same conversation with the bot’s own model, permissions and memory. The input carries `scheduledTask`, `schedule`, `lastRun` and an `event` that says the user wrote nothing new. The run ends once the bot has answered and any work it started has come back, even if later times were missed meanwhile.

| Outcome | Meaning |
| --- | --- |
| Completed | The bot gave its result. |
| Failed | The provider or the task failed. |
| Interrupted | The user stopped it, or the service or provider stopped. The task may have been partly done. |
| Missed | It never started. |

- **A due time is handled once.** The next one is always later than the last one recorded, even if the clock is set back.
- **An hour of grace.** Work waits up to 60 minutes for a busy bot or a missing connection, and the service tries to reconnect once a minute meanwhile. After that it is missed.
- **Missed work doesn’t run by itself.** The card shows it and a notification says so. **Run now** starts it.
- **The last outcome comes first.** `lastRun` holds the previous run’s time, outcome and result. The bot is told to check whether an action already happened before repeating it. This is an instruction to the model. Use **Ask me** for a bot whose repeated actions need a guarantee.
- **Only the user starts recurring work.** A bot can create or resume a schedule only in a turn that answers the user. It can pause or stop one until the user stops its work. Each run can start eight threads, as a user message can.

## Time

Times follow the computer’s time zone. A time that daylight saving skips runs an hour later. A time that occurs twice runs once. The service sleeps until the next due time with an alarm that also goes off after suspend and when the clock is changed.

The service has to be running. `make install` adds `bloodyd` to the programs that start at login, with the PATH of the shell that ran it so the service can find `codex`. Run `make install` again if `codex` moves. Remove `~/.config/autostart/bloodyd.desktop` to start the service only with the window.

Schedules are stored with their bot in `workspace.sqlite`. A run is recorded before its request is sent, so a crash leaves it interrupted instead of repeating it.
