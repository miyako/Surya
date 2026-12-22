# _SuryaCodec (internal convention)

Decodes protocol 1 envelopes from the process and from the HTTP server into
`{ok; value}` or `{ok; error}`, and rejects any other shape. Use the public methods of
[Surya](Surya.md).
