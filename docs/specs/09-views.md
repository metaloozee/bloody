# 09 · Right-pane views

A view opens over the right pane, beside the main conversation. The back arrow returns to whatever was there before, including an open side thread and its draft. Opening another bot or thread closes the view.

## Files

A turn that changes files leaves one card in its conversation, whether it succeeds or fails. The card leaves out files the turn deleted again and changes that were declined or couldn’t be applied. The provider reports only the changes it makes with its editing tools. A file written by a shell command gets no card.

The preview shows the file as it is on disk now and follows later changes. It shows UTF-8 text up to 1 MiB and images up to 32 MiB, and never edits or runs a file. The window reads the file itself, so the workspace stores only its path.

## Activity

The terminal icon in the header opens a timeline of the conversation’s work, grouped under the request that started it. [08](08-interface.md) sets how it looks. The view is read-only.

- **Steps.** Commands, files read and edited, searches, web pages, other tools, notes the bot writes along the way and each approval decision. Codex and Claude report them differently, but they read the same.
- **Output.** Opens under a command, with its exit code when that isn’t zero. Codex sends it as it arrives, Claude when the command ends. It shows without colors or cursor movement. For the other kinds, Claude’s output is kept only when the step failed.
- **Interrupted.** A step still running when the work ends is marked interrupted.
- **Kept with the workspace.** For each conversation, the last 20 requests and 100 steps, the last 4 KiB of a step’s output and 64 KiB of output in all. The oldest goes first.
- **Older workspaces.** Commands recorded before the timeline existed become its first entry, without times.

## Browser

There is no browser view, because neither provider gives a client anything to show. For Codex app server 0.180.0 this was checked against the schemas the binary generates, which list 197 requests and 88 notifications:

- `BrowserTab` and `BrowserHistory` describe a tool card. They hold an ID, a title and a URL, with no picture of the page.
- No request or notification carries a page image, a frame stream or input for a page, so the user could neither watch nor take control.
- The other browser types are configuration.

Check again when the pinned Codex version changes. A provider that streams its browser can use the same pane.
