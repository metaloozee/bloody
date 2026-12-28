# Bloody

Bloody is a native desktop messenger for local agents. The chief of staff is also named Bloody.

## Run the scaffold

Install [Blood](https://github.com/anomalyco/blood#readme), Clang 16+ and Make. The workspace pins the Blood release.

```sh
make check
build/bloodyd | build/bloody
```

The service emits the default bot profile once. The desktop entry point reads it and prints `Bloody`. This smoke test uses standard input and output. It opens no window and makes no model calls.

## Package boundaries

- `apps/desktop` owns presentation and user input.
- `apps/daemon` owns local execution and will connect persistence and providers.
- `pkg/bots` defines the bot profile both processes understand.
- `pkg/codex` translates approval reviewer preferences for Codex. The reviewer alone does not enforce a sandbox.

Keep provider details out of the desktop. Both shared packages have zero host capabilities.
