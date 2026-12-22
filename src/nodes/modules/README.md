# Node Modules

Physical grouping of node implementations and their engines. The graph runtime still lives in
`nodes/runtime/` during the first migration pass; each node family will be extracted from the
monolith into its module folder incrementally.

```text
visual/source/       generators and visual sources
visual/fx/           visual processors/effects
audio/instrument/    sound sources and synthesizers
audio/sequencer/     sequencers and MIDI timing engines
audio/shared/        shared DSP engines used by several audio nodes
midi/                MIDI clip data, tools and files
```
