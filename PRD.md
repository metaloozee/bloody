# Bloody — Product requirements

**Approval.** The product owner’s approval freezes this document. Use it to define product scope, evaluate user journeys and resolve conflicts between module specifications. Technical specifications and architecture decision records (ADRs) must preserve these requirements. The product owner amended U6 and the conversation interface in December 2026. [ADR 0001](docs/adr/0001-conversation-first-interface.md)

## Product

Bloody is a native desktop messenger for people who want to delegate work on their own computer using AI subscriptions they already have. Bloody is also the name of the built-in chief of staff.

**The user gives Bloody a goal, can follow the work as it happens and receives the result in the conversation where they asked.** The user can also work directly with any specialist. Coordinating agents must never require the user to relay messages between them.

## Use cases

| User request | Expected outcome |
| --- | --- |
| “Find out why traffic fell after Friday’s release.” | Bloody asks a research bot to identify affected pages and an engineering bot to examine the release. They exchange findings. Bloody checks the evidence and returns one explanation with links to both investigations. |
| “Compare these vendors while we keep planning the launch.” | The bot opens a side thread for the comparison. The user can refine the comparison without interrupting launch planning. The conclusion returns to the main conversation. |
| “Every morning, tell me which changes need my review.” | A specialist checks the configured sources while the machine is available. It reports new decisions and remembers what the user already resolved. |
| “Show me the page you’re looking at.” | For a provider that exposes a live browser, the user sees the page beside the conversation and can pause the bot or take control. |

## User stories and acceptance criteria

### Start with Bloody

| ID | As a user, I want to… | Complete when |
| --- | --- | --- |
| U1 | Get started by talking to Bloody | First launch opens the chief’s conversation. Bloody asks what to call me, what I do and how I want to use the workspace. My answers inform future conversations without repeating onboarding. |
| U2 | Use my existing subscription | Bloody detects a signed-in Codex CLI or Claude Code, shows the connection and available models, and lets me select one without re-entering credentials. If sign-in is missing or expires, I see how to reconnect and keep my history. |
| U3 | Choose how each bot acts | I can see and change the provider, model and permission mode for each bot. Before a change affects active work, I can see what will continue, pause or require a new session. |

### Work with a team

| ID | As a user, I want to… | Complete when |
| --- | --- | --- |
| U4 | Create a specialist | New Bot lets me give a bot a name, avatar, role, instructions and execution preferences. It appears in the sidebar with its own ongoing conversation and memory. |
| U5 | Pick up where I left off | Each bot remembers its own work across restarts. Changing providers preserves local identity, instructions and history. If the provider cannot resume a session, Bloody identifies the interruption before continuing in a fresh session. |
| U6 | Follow a separate line of work | A bot starts a side thread when part of my request deserves its own conversation. Its card appears in the conversation where it started. Both conversations accept messages independently. Closing the pane leaves work running. I can reopen the thread from its card and see its result in the parent. |
| U7 | Delegate without managing every exchange | Any bot can contact another permitted bot, share relevant context and receive a reply. I can inspect who asked for what, what was shared and how the result informed the answer. |
| U8 | Know when my input matters | The coordinating bot evaluates replies, identifies unresolved work and brings decisions or failures back to the originating conversation. I can intervene or stop work while it runs. |

### Stay in control

| ID | As a user, I want to… | Complete when |
| --- | --- | --- |
| U9 | Understand what a bot is doing | I can follow streamed replies, inspect available tool activity and distinguish running, waiting, completed, interrupted and failed work. An interrupted action never appears as a success. |
| U10 | Leave work running | Closing the window leaves the local service running. Reopening it restores current progress and pending decisions. Desktop notifications lead to the conversation that needs me. |
| U11 | Assign recurring responsibilities | I can set, inspect, pause and stop a recurring goal. After sleep or shutdown, Bloody shows missed or interrupted work and checks its last known outcome before retrying an action with side effects. |
| U12 | Recover from provider limits | If a model, tool or subscription becomes unavailable, the bot explains the blocker and preserves the task. Switching accounts, providers or billing routes requires my choice. |

## Conversation interface

- **Sidebar.** List bots by avatar and name with unread badges and working indicators, Bloody first. Anchor New bot and Usage at the bottom. Keep side threads out of the sidebar. Allow the sidebar to collapse.
- **Main pane.** Open Bloody by default. Center the active bot’s name above a readable message column, with its settings beside it. Use incoming and outgoing bubbles, an expanding composer at the bottom and inline cards for side threads and delegated work.
- **Right pane.** Show one selected side thread, browser, file preview or terminal view alongside the main conversation. Open a side thread from its card and give it its own composer. Collapse the sidebar when the two panes need the space. Closing a view preserves conversation state.
- **Usage.** Show how much of the provider’s allowance is left and when it resets.
- **Self-explanatory layout.** Avoid taglines, helper text and secondary labels. If a screen needs them to make sense, change the layout.
- **Desktop behavior.** Follow the system appearance and typography. Keep primary actions keyboard accessible. Show activity and decisions in context, with text or icons that remain understandable without color.

## Authority and data

**The upstream provider controls access to the computer, shell, files, network and connected tools.** Bloody exposes only capabilities the active provider supports. Codex and Claude are the supported providers. Each new bot defaults to **Approve for me**.

| Mode | Who reviews actions that need escalation |
| --- | --- |
| Ask me | The user sees the requested action and can approve or deny it. |
| Approve for me | The provider reviews eligible actions automatically. Requests that still require user input surface in the conversation. |
| Full access | The user explicitly enables the provider’s broadest execution access. Provider restrictions and remaining consent prompts still apply. |

- Apply the current permission choice before starting or resuming work. If the provider cannot honor it, pause and explain the available choices. A permission reduction must cover active work before the UI reports it as effective.
- Delegation cannot widen authority. A request must fit both the sender’s and recipient’s permissions. If a handoff needs broader access, return the decision to the user.
- Keep bot memory and conversations separate by default. A handoff shares only the context needed for the assignment. The user can inspect the exchange.
- Keep the durable workspace on the user’s machine. Model requests and tool calls may send relevant data to the selected provider or connected service. The provider owns login credentials and usage accounting. Bloody does not copy subscription tokens into workspace storage.

## Shared architecture

```text
Native Blood desktop
        ↕ local IPC
Blood background service ─── Local SQLite workspace
        ↕
Provider adapters ────────── Installed provider clients
                                      ↕
                             Models and permitted tools
```

| Boundary | Responsibility |
| --- | --- |
| Native desktop | Presents conversations, settings, approvals and live views. Reconnects to the service without starting duplicate work. |
| Background service | Owns bot and thread lifecycles, routes messages, coordinates delegation, tracks goals, schedules work and delivers notifications. Continues independently of the window while the machine is awake. |
| Local workspace | Preserves profiles, instructions, memory, conversation history, thread relationships, assignments, decisions, schedules and provider session references. |
| Provider adapters | Discover authentication and models, translate permissions, start or resume sessions, stream events and interrupt work. The Codex adapter uses the local Codex app server. The Claude adapter runs the user’s installed Claude Code. |
| Provider clients | Authenticate the user, account for subscription usage and enforce access to tools and the host. |

**Continuity belongs to Bloody.** A bot is a persistent identity. A thread is a conversation owned by one bot. A provider session supplies execution context for a thread. A goal can span many threads and sessions. Replacing a provider session must preserve these relationships.

**Local execution requires an available machine.** Bloody does not promise unattended execution while the computer is asleep or offline access to hosted models. The desktop and background service share one workspace without a required Bloody cloud account.
