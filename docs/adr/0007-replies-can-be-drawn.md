# ADR 0007 · Replies can be drawn

**Status.** Accepted, December 2026.

## Context

Replies were plain text. A comparison of three plans or six months of spending is hard to read that way. Bots already write text through Codex and Claude Code, so whatever draws a reply has to be written as text, arrive in pieces and still be readable where only words can show.

## Decision

1. **A reply is Markdown, and a fenced `openui` block in it is drawn.** The block is written in OpenUI Lang, which has one named component per line. A line that arrives can be drawn before the rest, and a wrong one doesn’t spoil the others.
2. **Bloody has its own reader and renderer, in Blood.** OpenUI’s own is for React and needs a browser engine. `openui.blood` reads the language, `reply.blood` turns a reply into parts, `page.blood` lays them out and `rich.blood` draws them.
3. **The components are a fixed, small set.** They hold text, numbers and suggestions. A reply can’t load an image, run code or call a tool. A link opens an `http`, `https` or `mailto` address or a file on this computer, only when clicked, and its tooltip shows which. A button can’t open a file.
4. **Suggestions are messages.** Clicking one sends its text as the user’s, visibly. It is never an approval.
5. **The stored message is the text the bot wrote.** Nothing about the drawing is saved, so a later version can draw old replies better. Notifications and cards use only the words.

## Consequences

- The system prompt describes the components, which adds about 500 tokens to each new session. The prompt and the reader have to change together.
- Models write OpenUI Lang less surely than Markdown. A block that can’t be read says so in its place.
- Everything in a reply is measured before it is drawn, so its text can be selected across blocks and a long conversation stays quick.
- Geist has no italic here, so emphasis looks like the words around it.

## Alternatives considered

- **Markdown alone.** It has tables but no charts, figures or suggestions.
- **A web view with OpenUI’s or assistant-ui’s components.** It brings a browser engine into a native window, with its own text selection, focus and scrolling.
- **Interface described in JSON.** It takes more tokens, and half of a JSON document can’t be read.
