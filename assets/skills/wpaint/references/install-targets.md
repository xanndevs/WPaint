# Skill install targets

`wpaint-cli skill list` prints the exact resolved folders on the current machine.
`wpaint-cli skill install --target <id> [--project]` writes `SKILL.md` and
`references/` below the folder shown for that target. `--target all` installs
every target (shared directories are deduplicated). Existing files are skipped
unless `--overwrite` is passed.

| Target id | Agent | User scope (this computer) | Project scope |
| --- | --- | --- | --- |
| `agents` | Universal `.agents/skills` | `~/.agents/skills/wpaint` | `.agents/skills/wpaint` |
| `codex` | OpenAI Codex | `~/.agents/skills/wpaint` | `.agents/skills/wpaint` |
| `opencode` | OpenCode | `~/.config/opencode/skills/wpaint` | `.opencode/skills/wpaint` |
| `claude` | Claude Code | `~/.claude/skills/wpaint` | `.claude/skills/wpaint` |
| `cursor` | Cursor | `~/.cursor/skills/wpaint` | `.cursor/skills/wpaint` |
| `copilot` | GitHub Copilot | `~/.copilot/skills/wpaint` | `.github/skills/wpaint` |
| `gemini` | Gemini CLI | `~/.gemini/skills/wpaint` | `.gemini/skills/wpaint` |
| `devin` | Devin Local / Windsurf | `~/.config/devin/skills/wpaint` | `.devin/skills/wpaint` |
| `windsurf` | Windsurf legacy paths | `~/.codeium/windsurf/skills/wpaint` | `.windsurf/skills/wpaint` |
| `grok` | Grok Build | `~/.grok/skills/wpaint` | `.grok/skills/wpaint` |

On Windows the same paths are resolved relative to `%USERPROFILE%`; OpenCode
still uses `%USERPROFILE%\.config\opencode`. Use the native separators printed
by `wpaint-cli skill list`.

## Portable export

`wpaint-cli skill export --output DIR` creates `DIR/wpaint/SKILL.md` and
`DIR/wpaint/references/`. Copy that `wpaint` directory to the same relative
skills folder on another machine or operating system. `--flat` exports only
`SKILL.md` to the exact file path given with `--output`.

## Opt-in MCP registration

`--register-mcp` is never enabled by default. It registers the local WPaint MCP
server in these client configuration files:

| Target | User scope | Project scope | Format |
| --- | --- | --- | --- |
| `opencode` | `~/.config/opencode/opencode.json` | `opencode.json` | `mcp.servers.wpaint` local command array |
| `claude` | `~/.claude.json` | `.mcp.json` | `mcpServers.wpaint` |
| `cursor` | `~/.cursor/mcp.json` | `.cursor/mcp.json` | `mcpServers.wpaint` |
| `gemini` | `~/.gemini/settings.json` | `.gemini/settings.json` | `mcpServers.wpaint` |
| `codex` | `~/.codex/config.toml` | `.codex/config.toml` | `[mcp_servers.wpaint]` |

Existing JSON files are backed up as `<file>.wpaint.bak` before merging. Codex
TOML is appended to and backed up the same way; a different existing
`[mcp_servers.wpaint]` section is reported for manual editing. Use
`--mcp-binary PATH` to select the executable (on Windows `wpaint-mcp.exe`) and
`--mcp-workspace DIR` to bake a workspace root into the registration. Without a
workspace the server uses its working directory by default; paths passed to
tools must stay inside the current directory or an allowed root.
