# Program Image JSON adapter rules

- A JSON object is an unordered mapping. Never infer semantic order from key insertion, textual order, a JSON library's
  iteration order, hash order, or JavaScript property enumeration. This applies especially to `exports`.
- Look up object members by their names. When a bridge needs indexed export descriptors or frames, explicitly derive a
  canonical order by unsigned UTF-8 bytes of the export name and use that same order for loading, input submission and
  frame reading. Keep source-site and image arrays in their specified list order.
- Serialization may use any property order. Tests must permute object members and confirm that named values, events and
  machine state are unchanged. Do not add ordering guarantees to the FacIO program-boundary language semantics.
