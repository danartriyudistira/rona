# Per-node demo library

One folder per node type, mirroring the palette categories:

```text
<domain>/<category>/<node-type>/
  README.md      usage, parameters, tutorial notes
  preview.png    optional screenshot/thumbnail
  demo.rona      small project using this node (later also demo.ronasource)
  metadata.json  optional docs/library metadata
```

Media used by a demo goes under `media/<audio|images|...>/library/nodes/<domain>/<category>/<node-type>/`
so large assets are not mixed into runtime `resources/`.
