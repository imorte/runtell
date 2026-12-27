# miniz

miniz 3.1.2, from <https://github.com/richgel999/miniz>, commit
`77d0dce8627735138c51770d1799a1ef48f2117d` (2026-07-01). The files are unchanged.

Only what compressed records need is here: `miniz.c`, `miniz_tdef.c`, `miniz_tinfl.c` and the
headers. The build switches everything off except for compressing and decompressing. The one file
that is ours is `miniz_export.h`, which the build of miniz would generate. MIT license, see
`LICENSE`.
