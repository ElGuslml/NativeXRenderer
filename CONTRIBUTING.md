# Contributing to NativeXRenderer

Thank you for helping. NativeXRenderer is shared by every game that uses it, so a change here has to keep working for
games you may never run. This page explains how to report a problem and how to send a change.

For a quick question, or to talk about a larger change before you write it, join the
[Discord server](https://discord.gg/XQtM5TmNs8).

## Reporting a problem

Open an issue with the **Bug report** template. These details decide whether a problem can be found:

- **The startup log's line,** for example `NativeXRenderer 0.12.0 (v0.12.0-3-g1a2b3c4)`. It gives the version and the
  commit. If you build from a copy with your own changes, say so.
- **The game and its XDK version.**
- **The GPU, its driver version and the OS.**
- **The settings you changed** from the game's defaults: resolution, render scale, antialiasing, upscaler.
- **Whether the SDK's Xenos path shows the same problem.** If it does, the problem is not NativeXRenderer's.
- **The log,** attached, and a screenshot or a short video if the problem is visible.

For help bringing up a new game, use the **Integration help** template and say which step of
[`docs/integrating-a-game.md`](docs/integrating-a-game.md) you are on.

## Sending a change

**Branches.**
- Pull requests target `main`, the 0.12 line, for the ReXGlue SDK 0.13.
- A fix that games on the 0.11 line need, for the SDK's `recomp` branch, may also be proposed for `0.11.x`. It is
  released there as a `PATCH` version.

**What a change must keep true.**
- **No game-specific code or addresses in this repository.** They live in the game's repository: the hook file, the
  profile, the engine's hooks. When a game needs something from the core, add it in a general form: a profile field,
  a setting or a function, documented for any game.
- **New behavior is off by default,** behind a setting or a profile field. It changes nothing for a game that does not
  ask for it. Turning it on by default is a later, separate decision, made once more games have tested it.
- **The hook definitions stay in the game's executable,** never in this library (see
  [`hooks.h`](include/native_x_renderer/hooks.h)).
- **The public interface changes only on purpose.** Read [`docs/public-interface.md`](docs/public-interface.md). A
  change to a public header, a profile field or a public setting:
  - raises `MINOR` in [`version.h`](include/native_x_renderer/version.h);
  - says in `CHANGELOG.md` what a game changes;
  - lists any new setting in that document's groups.

**Decisions.** Write each decision of your change as an entry in [`docs/decisions.md`](docs/decisions.md), titled
`D-next: <title>` (`D-next-2`, ... for more than one), and refer to it as `D-next` in the code's comments. The entry
says what was decided, why, how, and what would make us revisit it, as the entries before it do. The numbers are given
when the pull request is merged, in the order merged. Old entries are never rewritten: a decision that changes gets a
new entry that supersedes the old one.

**Changelog.** Add a line under `## Unreleased` in [`CHANGELOG.md`](CHANGELOG.md): under *Changed* if a game must change
something, *Fixed* or *Added* otherwise.

**Testing.** Say in the pull request:
- which games you ran, with which line and SDK, and on which GPU and driver;
- what you compared: screenshots before and after, frame times, the log's new warnings;
- for a change to how draw state is read, the observer's result on a game (`native_x_renderer.verify`, F10: every draw
  rebuilt);
- that the game still runs on the SDK's Xenos path when NativeXRenderer is off.

**Style.**
- **Language.** English everywhere: code, comments, documents, commit messages.
- **Code.** C++23. Follow the surrounding code: 2-space indent, the SDK's naming (`PascalCase` functions,
  `snake_case` variables, members ending in `_`, `kConstant`).
- **Comments.** A comment says why, with the decision it comes from (`D123`).
- **Commits.** One commit per decision where possible, its message starting with the decision (`D-next: ...`).

## Keeping your own copy

If your project keeps a copy of this repository with its own changes, please:
- **Number your decisions apart from this log,** for example with your project's prefix. A `D200` in your copy and a
  `D200` here should not be confused.
- **Keep the startup line's version and commit.** A report then says which NativeXRenderer it is about.
- **Send back what is not specific to your game:** fixes, platform support, performance. Every project benefits, and
  your copy gets easier to update.

## License

NativeXRenderer is under [GPL 3.0](LICENSE) with [additional terms](ADDITIONAL-TERMS.md). By sending a pull request you
agree that your contribution is released under them.

## Releases (maintainers)

1. Set the version in [`include/native_x_renderer/version.h`](include/native_x_renderer/version.h).
2. In `CHANGELOG.md`, rename `## Unreleased` to the version and the date.
3. Commit it as `Version X.Y.Z`.
4. Tag `vX.Y.Z` (annotated), and push the branch and the tag.
5. Create a GitHub release from the tag, with that version's `CHANGELOG.md` section as its notes.
