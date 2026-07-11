# Authorized reference material

Place private, non-committed analysis inputs under reference/authorized:

1. The exact Sekiro Online release archive or DLL to analyze.
2. A text export, screenshot, or stable link recording the author's permission
   to decompile or reverse engineer it.
3. The release version and original download URL.
4. A SHA-256 manifest generated before any analysis.

These files stay local. Analysis notes may record function purpose, interfaces,
packet observations, signatures, and behavior, but distributable source must be
an independent implementation.

Suggested layout:

    reference/authorized/
      permission/
      sekiro-online-<version>/
      hashes.sha256

Static analysis can begin once those files are present. Dynamic analysis also
requires Sekiro and an isolated test save.
