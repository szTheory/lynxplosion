# Private planning

A full public clone can build and run `sh scripts/check.sh` without GitHub
credentials or OpenGSD. CI uses the same command. Reviewed, reproducible
evidence belongs in `docs/`, `tests/` or `fixtures/` as appropriate.

Collaborators with access to the private planning repository can sign in with
`gh auth login` and run these commands from the public repository:

```sh
sh scripts/planning.sh mount
sh scripts/install-public-push-guard.sh
```

`mount` clones the private repository into the ignored `.planning/` path.
OpenGSD still runs from the public root and reads and writes its usual files.
Each checkout follows its own branch. Switching between public branches that
have this setup leaves the mount in place. Use a separate worktree to inspect
older revisions that tracked `.planning/`. If updating an older clone, save
any local planning edits outside the public checkout before pulling the
migration and mounting. For a separate GSD worktree, mount planning there too
and coordinate edits against the shared private branch.

At a GSD metadata checkpoint, use `sh scripts/planning.sh save [message]`.
Use `sh scripts/planning.sh sync [message]` to save and push to private
`main`. Sync checks the GitHub repository's visibility and the configured
Git destination before pushing. A non-fast-forward push leaves the local
commit in place. Review and reconcile the private branch there before
syncing again. OpenGSD's root metadata commit is disabled so its normal
workflow can write planning files without staging them in public Git.

Keep library inventories, machine-specific paths, owner-specific notes and
raw test output under the ignored root `.local/` or outside the checkout.
This applies to both repositories. Keep controlled fixtures and sanitized
reproduction steps in the public tree only when they are intended for
publication and have the required rights and provenance.

The local pre-push hook checks outgoing commit trees, including intermediate
commits, for private workspace paths. The gate checks the public index and
branch history and keeps the existing PII, credential and binary scans.
Install the hook in every public clone used to publish. Git hooks are local
and bypassable. A path guard cannot recognize an inventory copied into an
ordinary source file. Review staged public changes before publishing.

Older planning files remain accessible through public history. Links to
previously published qualification records point to their public revisions.
