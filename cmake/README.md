# Coldi build targets

- The [LibreELEC recipe](../docs/appliance/build-image.md) cross-compiles Linux GBM with GLES for Pi 3 and Pi 5.
- The [desktop checks](../docs/appliance/handoff.md#desktop-checks) use Linux X11 with GL. Use a separate build directory for each configuration.

Start at [CMakeLists.txt](../CMakeLists.txt). The platform files select dependencies, `treedata` registers source directories and `installdata` lists runtime files. The fixed interface is packed separately from `media/ui`. Keep the native TexturePacker and JsonSchemaBuilder source paths stable because LibreELEC builds them directly.
