# Private reference inputs

Keep reference inputs local and uncommitted. For each supplied artifact, record
the release/version, source, and SHA-256 before analysis.

Suggested layout:

    reference/private/sekiro-online-<version>/
      hashes.sha256

Analysis may begin immediately on locally supplied inputs. Analysis notes may
record function purpose, interfaces, packet observations, signatures, and
behavior, but distributable source must be an independent implementation.
