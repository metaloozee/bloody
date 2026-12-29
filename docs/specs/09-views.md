# 09 · Right-pane views

A view opens over the right pane, beside the main conversation. The back arrow returns to whatever was there before, including an open side thread and its draft. Opening another bot or thread closes the view.

## Files

A turn that changes files leaves one card in its conversation, whether it succeeds or fails. The card leaves out files the turn deleted again and changes that were declined or couldn’t be applied. The provider reports only the changes it makes with its editing tools. A file written by a shell command gets no card.

The preview shows the file as it is on disk now and follows later changes. It shows UTF-8 text up to 1 MiB and images up to 32 MiB, and never edits or runs a file. The window reads the file itself, so the workspace stores only its path.

## Activity

The terminal icon in the header lists a conversation’s last ten commands with their output, and an exit code when it isn’t zero. What the bot is doing now and each approval decision come after them. The view is read-only. Codex sends output as it arrives, Claude when the command ends. Bloody keeps the last 4 KiB of each command’s output with the workspace, without colors or cursor movement when shown. A command still running when the work ends is marked interrupted.

## Browser

There is no browser view, because neither provider gives a client anything to show. For Codex app server 0.180.0 this was checked against the schemas the binary generates, which list 197 requests and 88 notifications:

- `BrowserTab` and `BrowserHistory` describe a tool card. They hold an ID, a title and a URL, with no picture of the page.
- No request or notification carries a page image, a frame stream or input for a page, so the user could neither watch nor take control.
- The other browser types are configuration.

Check again when the pinned Codex version changes. A provider that streams its browser can use the same pane.
