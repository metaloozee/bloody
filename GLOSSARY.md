# Bloody

Bloody is a desktop messenger for working with bots on the user’s computer. The same name refers to the built-in chief of staff.

## Language

### Workspace and bots

**Workspace**

The user’s local collection of bots, conversations, goals, decisions and preferences. It survives changes to the user’s provider account.

_Avoid_ — Project, working directory

**Bot**

A persistent identity in the workspace with its own profile, memory and conversations. Switching models or providers leaves the bot’s identity intact.

_Avoid_ — Agent, assistant, model

**Chief of staff**

The built-in bot named Bloody and the user’s default point of contact. Use “the chief” when “Bloody” could also mean the application.

_Avoid_ — Main agent, supervisor

**Specialist**

A bot the user creates for a particular role. A specialist can work directly with the user or coordinate work with other bots.

_Avoid_ — Subagent, worker

**Bot profile**

The bot’s name, avatar, role, standing instructions and execution preferences.

**Execution preferences**

The user’s choice of provider, model and permission mode for a bot.

**Memory**

Information a bot retains for future work, such as the user’s preference for short morning briefings. Each bot’s memory is private to that bot by default.

_Avoid_ — Transcript, conversation history

### Conversations

**Thread**

A conversation owned by one bot, with its own message history. “Conversation” is the user-facing name for a thread.

_Avoid_ — Session, chat window

**Main thread**

The ongoing conversation the user enters when opening a bot. Each specialist has its own main thread, just as the chief does.

**Side thread**

A separate conversation a bot starts from another thread for focused work. It accepts its own messages and stays active when its pane closes.

_Avoid_ — Sub-thread, fork, specialist

**Thread card**

The entry in a parent thread that marks where a side thread started, shows its latest state and opens it.

_Avoid_ — Link, attachment

**Parent thread**

The thread from which a side thread was opened and where its result returns.

**Originating thread**

The thread where a request began and where its answer or pending decision belongs. If the user asks a question in a side thread, that side thread is the origin of the question.

**Message**

A single communication from the user or a bot, including a request or reply sent between bots.

**Conversation history**

The record of what was said in a thread. A user can revisit a message even if the bot never retained its contents as memory.

**Context**

The information available for a particular piece of work, such as instructions, relevant messages and selected memories.

### Goals and delegation

**Goal**

An outcome the user wants a bot to achieve. A single goal can span several threads, bots and provider sessions.

**Recurring goal**

An ongoing responsibility that comes due on a schedule. Completing today’s review leaves tomorrow’s review due.

**Run**

One attempt to carry out work for a goal. A retry is a new run, while a pause and continuation belong to the same run.

**Occurrence**

One scheduled instance of a recurring goal. A missed occurrence has no run, and a retried occurrence may have several.

**Delegation**

One bot asking another bot to take responsibility for part of a goal. Opening a side thread alone leaves responsibility with the same bot.

**Assignment**

The specific work entrusted to another bot, such as checking whether a release caused a traffic drop.

_Avoid_ — Goal, thread

**Handoff**

The exchange that gives the receiving bot its assignment and the context needed to carry it out. The rest of the sender’s memory and conversation history remain separate.

**Coordinating bot**

The bot responsible for evaluating replies and bringing the result or unresolved decisions back to the originating thread. This role belongs to a particular request and can fall to the chief or a specialist.

**Decision**

A choice the bot brings to the user to resolve, such as which vendor to pursue. An approval is a decision about permission to act.

### Providers and access

**Provider**

The service through which a bot uses models and tools under the user’s account. Codex is Bloody’s first supported provider.

**Subscription**

The user’s existing plan with a provider, including its usage limits. Several bots using the same subscription draw on the same allowance.

**Usage**

How much of a subscription’s allowance is left, as reported by the provider, and when it resets.

_Avoid_ — Quota, tokens

**Model**

The AI selected through a provider to interpret context and generate responses or propose actions.

**Provider connection**

The user’s selected account and billing route with a provider. Signing back into the same account can restore a connection without changing the bot.

**Provider session**

The provider’s working context for a thread. If that session expires, the same local thread can continue with a fresh provider session.

_Avoid_ — Bot session, conversation

**Capability**

An operation the provider supports, such as running a shell command or displaying a live browser. A supported operation may still require approval.

**Tool**

A means the provider makes available to a bot for acting on the computer or a connected service, such as a browser or file editor.

**Tool call**

One use of a tool for a specific purpose, such as opening a pricing page.

**Authority**

The actions a bot is permitted to take on a particular request. Delegated work is limited to what both sender and recipient are allowed to do.

_Avoid_ — Capability, permission mode

**Permission mode**

The user’s per-bot choice of access and review rules within the provider’s limits.

**Escalation**

A proposed action that needs additional review before it can proceed.

**Approval**

Permission granted for a proposed action by the user or an authorized provider reviewer. Approval alone says nothing about whether the action succeeded.

**Ask me**

The Codex permission mode in which the user reviews escalations and can approve or deny them.

**Approve for me**

The default permission mode for new bots. Codex reviews eligible escalations automatically and leaves decisions requiring personal input to the user.

_Avoid_ — Auto-approve, unrestricted access

**Full access**

The explicitly selected Codex mode that grants the broadest access the provider offers. Provider restrictions and any remaining consent requirements still apply.

_Avoid_ — Unlimited access

### Work status

**Running**

The bot is actively working on the request.

**Waiting**

Work remains open but needs something else before it can proceed, such as a user decision or another bot’s reply.

**Completed**

The requested work finished successfully.

**Interrupted**

Work stopped before a final outcome was confirmed. For example, after a connection loss, a message might already have been sent.

**Failed**

The attempt ended with a known failure. Earlier actions may still have taken effect.

**Missed**

Scheduled work came due without starting, such as a morning review while the computer was off.
