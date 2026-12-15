# Assets and cooking

`alpha_assets` converts files into CPU data.
Keep decoding and imports usable from a worker or a command-line tool.
The [renderer asset cache](../rendering_engine/resources/asset_cache.hpp) owns GPU uploads.
Pass device capabilities into a decoder as values when they affect its output.

## Following an asset

1. [`asset_database::scan`](asset_database.hpp) associates a source path with a GUID, importer and settings.
   A source asset's `.meta` sidecar carries its identity across renames.
   Move the sidecar with the asset and preserve unrecognised keys.
2. [`cook_project`](cook.hpp) prepares the project and [`cook_content`](cook.cpp) processes its assets.
   A frozen cook must fail if metadata needs updating and leave the sources untouched.
3. A cooked root supplies `asset_manifest.json` in place of sidecars.
   Look up the asset by GUID or logical path and use its cooked path when present.
   A packaged game may have neither the original source file nor a loose directory.
   Read runtime content through the [VFS](../core/vfs/vfs.hpp).

Game content can override built-in or plugin content at the same mounted path.
When adding an implicit dependency such as a default font, check that the cook includes it even when the project never names it explicitly.

## Determinism and caching

The [derived data key](derived_data_cache.hpp) must cover everything that changes an output.
Include the processor version, all input bytes, canonical import settings and relevant feature flags.
Bump the processor version when identical inputs produce a different representation.
Hash the bytes the processor consumed.
If a source changes during import, avoid caching an output under the wrong key.

Keep output order independent of the checkout path, job count and cache hits.
For streamed worlds, distinguish [partitioning objects into cells](world_partition.hpp) from [building their distant representations](hlod_build.hpp).
A change to a child can invalidate its ancestors.

## Verification

Start with the [database](../tests/assets/asset_database_tests.cpp), [cache](../tests/assets/derived_data_cache_tests.cpp) and [cook](../tests/assets/cook_tests.cpp) tests.
For a focused native check with Ninja, use fresh output directories.

```sh
./Binaries/alpha_cook --frozen --no-ddc --jobs 1 tests/fixtures/cook_determinism build/cook-one
./Binaries/alpha_cook --frozen --no-ddc --jobs 8 tests/fixtures/cook_determinism build/cook-many
python3 scripts/compare_cook.py build/cook-one build/cook-many
```

Repeat with `--archive` in separate directories for archive changes.
For cache changes, compare a cold cook, a warm cook and a cook after changing a dependency.
