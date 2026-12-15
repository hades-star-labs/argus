# Guidance for Claude

## Writing in the repository
Everything written into the repository (changelog, code comments, docs, commit messages) describes the project, not
the session that produced it. Leave out session context: no "as discussed", "the user asked", "this session", dates
of conversations, mistakes made and fixed along the way, or references to earlier drafts. Say what the thing is and
does, so it reads correctly to someone who was never in the conversation.

## Changelog
`CHANGELOG.md` follows Keep a Changelog 1.1.0. Add an entry under `[Unreleased]` with each notable change.
- One line per entry, in the user's terms: what changed, not how or why it came about.
- Group under Added, Changed, Deprecated, Removed, Fixed, Security; omit empty groups.
- No internal paths, tool versions or implementation detail unless a user of the project needs them.

## Commits
Subject and body only. No Co-Authored-By or other attribution lines.
