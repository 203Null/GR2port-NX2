# Switch 2 host file and memory services

The host adapters use the Switch 2 SDK with the physical mapping and direct-memory allocation logic from the original port. The CMake object target is gr2port_horizon_host. Before including this directory, set GR2PORT_LIBOUNCE_INCLUDE_DIR to the libounce headers. The game caller supplies a PS4 ABI wrapper that validates guest pointer ranges, tracks guest errno, and resolves the required imports.

- gr2_app0 implements read-only open, close, positional and sequential read, seek, and stat with a PS4-compatible 120-byte stat layout.
- gr2_archive reads either one ordinary PSARC file or a sequence of numbered parts. `/app0` recognizes a `GR2PART1` manifest at the original `.psarc` path and supplies the file's exact total size and part size. The guest continues to use the original filename, logical offsets and length. Adjacent numbered files carry the archive's contents.
- gr2_direct preserves independent direct offset and flexible memory budgets. On Switch 2 it maps physical pages when the process quota and loader hints permit. For a non-fixed writable mapping it can also allocate aligned backing inside the existing libounce heap, using measured free heap capacity. It never substitutes another address for a fixed-address request. CPU range checks should include the adapters' mapped spans.

Hardware verification covered concurrent 1406 MiB direct and 280 MiB flexible backing, separately tracked CPU read/write access, and fixed-address collision rejection. The allocator does not expose a CPU pointer as proof of Vulkan device accessibility. A future renderer integration must explicitly verify GPU buffer visibility and aliasing.
