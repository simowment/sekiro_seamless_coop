# Reference-Analysis Permission Record Template

This is an empty record template, not permission.

Complete a private copy only from authentic evidence supplied by the author or
relevant rights holder. Never fabricate a quote, signature, identity, date,
scope, or approval. Public availability, a download page, silence, an informal
third-party claim, or a project member's request does not by itself authorize
decompilation or reverse engineering.

Store the completed record and its raw evidence under
`reference/authorized/permission/`. Those completed files remain uncommitted.
Only this blank template belongs in source control.

## Record status

Default status: **Pending - not authorized**

Choose one only after review:

- [ ] Pending - evidence has not been received or reviewed.
- [ ] Insufficient/ambiguous - do not analyze.
- [ ] Verified for the exact scope and artifacts below.
- [ ] Revoked/expired - stop affected analysis and quarantine private work.

Status set by:

Status date/time and timezone:

Independent reviewer:

## Project and requester

Project: Sekiro Seamless Co-op

Purpose of requested analysis:

Person/team requesting permission:

Date the request was made:

Communication channel:

## Author or rights-holder identity

Name or established public identity:

Role and basis for granting permission:

Public profile/project link used to corroborate identity:

Private contact/account identifier, if needed for verification:

How control of that identity was verified:

Do not publish private account identifiers or contact information from the
completed record.

## Authentic permission statement

Evidence date/time and timezone:

Evidence channel and stable message/link identifier:

Exact permission statement, transcribed only from the authentic evidence:

```text
<No placeholder text counts as authorization.>
```

Context needed to interpret the statement:

Questions asked to clarify scope and the authentic responses:

Raw evidence filenames and SHA-256 values:

- Message export:
- Screenshot(s):
- Other corroborating record:

If the original evidence is unavailable, incomplete, edited without an
unaltered copy, or cannot be tied to the identity above, mark the record
insufficient rather than reconstructing it from memory.

## Exact authorized artifacts

Permission must be bound to the files actually analyzed.

| Artifact | Release/version | Original source URL | Size | SHA-256 | Covered by evidence? |
| --- | --- | --- | ---: | --- | --- |
| | | | | | |

Archive hash, if applicable:

Relevant release date and published filename:

Relationship between archive and extracted files:

Any artifact mismatch or later version requires renewed clarification; do not
assume permission automatically extends to every release or bundled component.

## Authorized scope

Check only actions explicitly covered by the authentic statement and context:

- [ ] Inspect PE metadata, imports, exports, resources, and strings.
- [ ] Perform static disassembly/decompilation for private analysis.
- [ ] Perform dynamic debugging in an isolated, legally owned game environment.
- [ ] Observe network packets and correlate them with controlled game events.
- [ ] Document high-level behavior and independent interface contracts.
- [ ] Publish sanitized behavioral findings, fingerprints, or signatures.
- [ ] Share private analysis material with named project team members.
- [ ] Retain private analysis artifacts for maintenance/revalidation.
- [ ] Other explicitly authorized action:

The following remain **not authorized** unless the evidence says otherwise and
the project separately approves them:

- [ ] Redistribute the original archive, DLL, assets, or bundled dependencies.
- [ ] Publish decompiler output or reconstructed proprietary source.
- [ ] Reuse proprietary implementation text in distributable project source.
- [ ] Share private Steamworks material, game files, or personal data.

Restrictions, conditions, expiry, attribution, or requested exclusions:

People or roles allowed to access the private inputs:

## Clean-room acknowledgement

Confirm all of the following before marking the record verified:

- [ ] Authorized observations will be labeled hypothesis, observed, or verified.
- [ ] Behavioral facts will be converted into independently specified
  interfaces; proprietary implementation text will not enter release source.
- [ ] Reference binaries, raw evidence, decompiler output, debugger databases,
  and captures will remain uncommitted.
- [ ] Release packages will contain no reference-mod or game-owned files.
- [ ] Analysis will stop if permission is revoked, becomes ambiguous, or does
  not cover the exact artifact/action.

Recorder name/alias and date:

Reviewer name/alias and date:

Review notes:

## Change or revocation log

| Date/time | Source | Change or revocation | Affected scope/artifacts | Action taken |
| --- | --- | --- | --- | --- |
| | | | | |

Until this record is verified against authentic raw evidence and exact artifact
hashes, no binary analysis is authorized by this document.
