# AINavDungeonSRO

Two Windows x86 tools for dungeon navigation and monster recovery on vSRO servers. Download the executables from [Releases](https://github.com/Gomixxxxx/ainavdungeonsro/releases) and double-click either one to open it.

## AINavData generator

The GameServer uses `AINavData_<region>.dat` files to choose waypoints between dungeon cells. If a routing table was generated for a different version of the mesh, cell indexes can fall outside the table and monsters can get stuck while returning to their spawn area.

`AINavDataGenerator.exe` recalculates routes from the DOF and the BSR/BMS meshes used by the server. It accepts a single DOF or processes all DOFs in a folder and its subfolders.

1. Open `AINavDataGenerator.exe` and select the server's extracted `Data` folder. It must contain `dungeon/dungeoninfo.txt` and the resources referenced by the DOF.
2. Select a DOF file or a folder containing DOFs. Choose a separate output folder.
3. Review the summary for the generated files, unreachable cell pairs, and portals with no traversable connection.
4. Stop the GameServer. Back up the old DAT **outside `Data/navmesh`**, copy the generated DAT into `Data/navmesh`, and restart the server.

The generator builds routes from the geometry and connections in the files. The GameServer validates movement at runtime.

## Monster recovery patcher

When the GameServer detects a stuck monster, it can free the spawn slot while the monster is still alive. The spawn then creates a replacement. If the problem repeats, monsters can accumulate.

`PatchGameServerMobRecovery.exe` patches compatible legacy x86 GameServer builds. When the stuck detector triggers, the monster keeps its spawn slot while alive, and the GameServer queues a return to its spawn point if the destination is valid. The patcher checks the instructions and structures it relies on before applying the patch.

1. Open `PatchGameServerMobRecovery.exe` and select your `SR_GameServer.exe`.
2. Save the patched copy under a different name. The patcher reports an error if the executable is incompatible.
3. Stop the GameServer, back up the existing executable, and install the patched copy under the original filename. Start the server and check that the same monster returns to its spawn point without an extra replacement appearing.

## Build

Install Visual Studio with the **Desktop development with C++** workload and CMake 3.20 or newer. Run these commands from the repository root.

```powershell
cmake -S . -B build -A Win32
cmake --build build --config Release
```

The executables are written to `build/Release`. The Release build statically links the C++ runtime.

Run either tool with `--help` to view its command-line options.
