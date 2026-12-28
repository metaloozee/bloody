# 01 · Domain model

**Draft for review.** [Product requirements](../../PRD.md) govern behavior. [Glossary](../../GLOSSARY.md) defines the vocabulary. The [record schema](01-domain.schema.json) defines fields, types, required values and enums. This specification defines relationships and operations across records.

**Keep three identities separate.** A bot owns its conversations. A thread keeps its history. A provider session can be replaced without replacing either.

## Ownership

```text
Workspace
├── Chief of staff and specialists
│   ├── Private memory
│   └── One main thread per bot
│       └── Side threads
│           Each thread has messages and up to one current provider session.
└── Provider connections shared by user choice

Originating thread → Goal → Run → Tool calls and decisions
                              └── Assignment → Recipient run
Recurring goal → Occurrence → Initial run and any retries
```

| Relationship | Invariant |
| --- | --- |
| Workspace → bot | One workspace per local data set. Its chief ID identifies the sole built-in bot, named Bloody. All other bots are specialists. Display names never identify records. |
| Bot → thread | Exactly one thread without a parent per bot. A side thread has one existing parent. Its owner is the parent’s bot, or the bot that was asked. Ownership and parent links are immutable. |
| Thread → message | Allocate sequence numbers starting at 1 within each thread. Order by sequence, including after reconnect. Only a bot-authored message carries a bot ID. The bot that asked posts its request and the shared context. No other bot can post. |
| Thread → session | At most one current session per thread. A provider connection and remote session reference together identify one local session belonging to one thread. Retired sessions remain attributable to past runs. |
| Goal → run | The request message belongs to the originating thread. Its owner coordinates the goal. The working thread identifies the executing bot. A different bot requires an assignment. |
| Run → assignment | An assignment is a thread whose bot differs from its parent’s bot. The parent’s bot delegated it. No bot appears twice in a chain. Recipient runs inherit the goal and occurrence. Retries retain the assignment. |
| Run → decision | A pending decision belongs to the run that raised it and appears in the goal’s originating thread. A linked tool call must belong to the same run. |

## Record conventions

Validate one record at a time against the schema, with date-time format checking enabled. Validate references and the invariants above against the resulting workspace before committing a change. Use UTC timestamps ending in `Z` and opaque, stable IDs. Omit optional fields when absent. References resolve inside the same workspace and to the indicated record kind.

The schema describes logical state. SQLite layout, transport envelopes, provider payloads and Blood types belong to their respective module specifications. The scaffold’s two-field bot profile covers only name and permission today.

**Example — a new chief before provider selection**

```json
[
  {"kind":"Workspace","id":"home","revision":1,"chiefId":"chief","onboarding":"open"},
  {"kind":"Bot","id":"chief","revision":1,"name":"Bloody","role":"Chief of staff","effective":{"mode":"ApproveForMe"}},
  {"kind":"Thread","id":"main","revision":1,"botId":"chief"}
]
```

## Operation contracts

The background service owns writes. Each write command carries a caller-generated request ID and expected revisions for records it changes. New records start at revision 1. Each changed record advances once per successful command.

- Commit all changes together. Return the affected records and revisions. A rejection leaves the workspace unchanged. External effects happen after acceptance and have their own outcomes.
- Replay the original result for the same request ID and input, even after reconnect. Reject reuse with different input as `RequestConflict`. Check replay before revisions. A repeated command must never dispatch another provider action.
- Reject stale revisions with `Conflict`, missing references with `NotFound`, malformed input with `InvalidInput`, illegal transitions with `InvalidState` and unauthorized requests with `Forbidden`. Include the affected record and reason when the caller can see them.
- Derive the actor from the calling context. Users control account selection, permission changes and personal decisions. Bots act only within their assigned context. Only the service accepts verified provider outcomes.

### Identity and conversations · U1–U6

| Command and inputs | Successful effect |
| --- | --- |
| `OpenWorkspace()` | Return the existing workspace or create the three example records together. The chief can start onboarding before a provider is selected. |
| `CompleteOnboarding(answers)` | Save the user’s answers as chief-owned memory and mark onboarding complete. Reopening resumes the main conversation. |
| `CreateSpecialist(profile)` | Create the bot and main thread together. Omitted permission defaults to `ApproveForMe`. Full access requires explicit user selection. |
| `Remember(botId, text, sourceMessageId?)` | Add private memory. A cited message must already be visible to that bot. |
| `OpenSideThread(parentId, title)` | Create an independently writable thread under the parent and record its card in the parent’s history. The owning bot issues this command. Keep the parent’s session and history intact. Closing either view has no domain effect. |
| `PostMessage(threadId, text, assignmentId?)` | Append one message attributed to the actor. Cross-bot messages require a matching assignment ID. Streamed fragments of a reply are provisional until finalized into one message. |
| `ReportToParent(sideThreadId, resultMessageId)` | Publish the selected result from the side thread into its immediate parent. Keep the rest of the history separate. |

### Provider continuity and permissions · U2, U3, U5, U12

| Command and inputs | Successful effect |
| --- | --- |
| `Connect(provider, accountRef, billingRoute)` | Identify the user-selected connection by that tuple. Store only non-secret references. Reauthentication of the same account preserves the connection. |
| `ChangePreferences(botId, preferences)` | Record the pending choice and expose affected runs. Block affected dispatches during the change. Keep the existing choice visible until enforcement is confirmed. |
| `ConfirmPreferences(botId, pendingRevision)` | After the provider confirms enforcement or incompatible work stops, promote the pending choice and clear it. Retire incompatible sessions. Reject stale confirmations. |
| `BindSession(threadId, selection, remoteRef)` | Bind a verified session matching the owner’s effective selection. Retire the prior session atomically. Surface failed resumption before starting fresh. |

A missing selection, expired connection, unsupported mode or exhausted allowance leaves work waiting with a reason. Offer recovery using the user’s choices. Never switch billing routes automatically. An undeliverable permission reduction keeps affected work blocked until resolved.

### Work and handoffs · U6–U12

| Command and inputs | Successful effect |
| --- | --- |
| `SetGoal(requestMessageId, outcome, schedule?)` | Capture the origin from the request. A one-time goal has no schedule. A recurring goal includes a recurrence rule and time zone. |
| `SetScheduleState(goalId, state)` | Pause or resume future occurrences, or stop scheduling permanently. Existing runs have independent status. |
| `RecordDue(goalId, dueAt)` | For an active schedule, record one occurrence per goal and due instant. Create its first run atomically if started, or mark it missed if it never started. |
| `StartRun(goalId, threadId, occurrenceId?, assignmentId?, retryOf?)` | Create a running or waiting attempt. Bind the session before provider execution. A retry references a failed or interrupted attempt of the same work and requires reconciliation of prior side effects. |
| `Delegate(senderRunId, recipientBotId, title, request, sharedContext)` | Open the recipient’s thread under the sender’s and record the request and shared context as its first messages, together with the card. Expose the exact shared excerpts and participants to the user. |
| `Reply(assignmentId, result)` | Pass the recipient’s final reply to the sender’s thread once all work below it has ended. The coordinator evaluates the reply before reporting a goal outcome. |
| `ProposeToolCall(runId, tool, action)` | Record the exact action under review. Recheck authority immediately before execution. |
| `RecordToolOutcome(toolCallId, state, outcome)` | Apply a verified transition to the named call and retain its outcome. A missing confirmation leaves the outcome unknown. |
| `RequestDecision(runId, question, toolCallId?)` | Create a pending decision and put the run into waiting. A linked action requires an explicit `approve` or `deny` answer bound to that exact proposal. |
| `ResolveDecision(decisionId, answer)` | Record one authenticated reviewer and answer. Only eligible escalations can use provider review. Reject answers to dismissed or superseded decisions. A denial prevents execution. |
| `TransitionRun(runId, state, reason?, resultMessageId?)` | Apply the lifecycle below. Completion links the final reply. A stop request first halts dispatch and reconciles outstanding actions. |

**Delegated authority.** Check every sender and recipient along the assignment chain, including current restrictions and any pending reductions. Permission modes are review policies, so comparing their names or ranking them cannot prove access. If the provider cannot enforce the combined limits, wait for the user. Isolate delegated work from unrelated conversation context and broader session privileges.

## Lifecycle

[Schedules](06-schedules.md) implement recurring goals without a separate goal record. A schedule belongs to a bot, and its occurrences and their outcomes belong to the schedule.

| Record | Allowed transitions |
| --- | --- |
| Run | Running ↔ waiting. Either can become completed, interrupted or failed. Terminal runs retain their outcome. |
| Decision | Pending → answered or dismissed. Invalidate pending approvals when the action, authority or session changes or the run ends. |
| Tool call | Proposed → denied or running. Running → succeeded, failed or unknown. Resolve unknown only with evidence of the outcome. |
| Schedule | Active ↔ paused. Either → stopped. |
| Occurrence | Started or missed at creation. A missed occurrence has no run. Retrying a started occurrence leaves its original due instant intact. |

Waiting, interrupted and failed runs carry a reason. A waiting run resumes only after all blockers clear. A run with an unknown side effect cannot report success or automatically repeat that action. A run binds to at most one session. If a bound session must be replaced, interrupt the run and continue with a linked retry after reconciliation.

## Read contracts

| Query | Result |
| --- | --- |
| `GetWorkspace()` | Chief, specialist profiles, main thread IDs, onboarding state and effective and pending preferences. |
| `ReadThread(threadId, afterSequence, limit)` | Messages strictly after the cursor in ascending order, the next cursor, parent and side thread links, current work and unresolved decisions. Start at zero. |
| `InspectGoal(goalId)` | Origin, schedule, occurrences, attempts, assignments, shared excerpts, replies, decisions and tool outcomes. |
| `GetContext(runId)` | Only the executing bot’s authorized instructions, selected memory, relevant thread messages and explicit handoff content. User inspection rights do not transfer to a bot. |

## Acceptance examples

1. **Concurrent bootstrap.** Two windows open an empty workspace. Both receive the same chief and main thread.
2. **Side thread origin.** The user asks for vendor pricing in a launch side thread. A specialist’s question returns there. Only the selected conclusion goes to the launch thread.
3. **Provider switch.** A connection expires mid-run. History stays visible. A fresh session keeps the thread ID, and a late approval for the retired session cannot authorize a new action.
4. **Delegation chain.** Bloody delegates to Atlas, which delegates to Forge. Forge has full access. A restriction on Bloody still blocks Forge’s delegated action.
5. **Lost acknowledgment.** The user reconnects after sending a message. Retrying the original command returns the same sequence number and creates no second message.
6. **Uncertain delivery.** Connectivity drops after sending an email. Mark the outcome unknown. Reconcile delivery before any retry.
7. **Sleep through a schedule.** Monday’s review is missed. Tuesday’s review starts once, even if the scheduler reports the same due instant twice.
