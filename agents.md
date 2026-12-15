# Agent Instructions

- Use the `.worktree/` folder inside this repository as the default location for all git worktrees.
- Do not create worktrees outside the repository directory unless the user explicitly asks for a different location.
- `.worktree/` is git-ignored; never commit it.
- OpenCode is configured in `.opencode/opencode.json` to place new worktrees under `.worktree/`.
