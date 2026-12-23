# Core Node

Everything that makes the Node Editor and node graphs run.

- `core/` ? graph model, compiler, node type registry/specs, port/type system, bypass, exposed params
- `runtime/` ? visual/audio/MIDI execution runtime (`node_graph_source`, preview runtime)
- `editor/` ? `NodeEditorWindow` and node canvas UI
- `modules/` ? node implementations grouped by domain/category; see `modules/README.md`

Future `.ronasource` / `.ronaplugin` packages plug into this subsystem.
