# AINavDungeonSRO

Dos herramientas de Windows x86 para la navegación y la recuperación de monstruos en servidores vSRO. Descarga los ejecutables en [Releases](https://github.com/Gomixxxxx/ainavdungeonsro/releases). Puedes abrirlos con doble clic. No requieren instalar Python.

## Generador de AINavData

El servidor usa los archivos `AINavData_<región>.dat` para elegir puntos de paso entre las celdas de un dungeon. Si la tabla se generó para otra versión de la malla, sus índices pueden quedar fuera de rango y los monstruos pueden atascarse cuando intentan regresar a su zona de origen.

`AINavDataGenerator.exe` vuelve a calcular las rutas a partir del DOF y de las mallas BSR/BMS que usa el servidor. Admite un archivo individual o todos los DOF de una carpeta y sus subcarpetas.

1. Abre `AINavDataGenerator.exe` y selecciona la carpeta `Data` extraída del servidor. Debe incluir `dungeon/dungeoninfo.txt` y los recursos referenciados por el DOF.
2. Elige un archivo DOF o una carpeta de DOF. Selecciona una carpeta de salida aparte.
3. Revisa el resumen. El generador indica qué archivos produjo y qué pares de celdas o portales quedaron sin ruta.
4. Detén el GameServer. Mueve el DAT anterior a una carpeta de respaldo **fuera de `Data/navmesh`**, copia el DAT generado a `Data/navmesh` y vuelve a iniciar el servidor.

La validación de una ruta durante el juego sigue a cargo del servidor. El generador calcula rutas con la geometría y las conexiones de los archivos.

## Parcheador de recuperación de monstruos

Cuando el GameServer detecta un monstruo atascado, puede liberar su cupo mientras el monstruo sigue vivo. El spawn crea entonces un reemplazo y los monstruos pueden acumularse si el atasco se repite.

`PatchGameServerMobRecovery.exe` aplica un parche a GameServer legacy x86 compatibles. Cuando se dispara el detector de atasco, conserva el cupo del monstruo vivo y encola su regreso al nido si el destino es válido. La compatibilidad se comprueba por las instrucciones y estructuras del ejecutable que usa el parche.

1. Abre `PatchGameServerMobRecovery.exe` y selecciona tu `SR_GameServer.exe`.
2. Guarda la copia parcheada con otro nombre. Si el código del ejecutable no coincide, el parcheador muestra un error.
3. Detén el GameServer, guarda el ejecutable anterior como respaldo y coloca la copia parcheada con el nombre habitual. Inicia el servidor y comprueba que el mismo monstruo vuelva a su nido sin generar un reemplazo adicional.

## Compilar

Usa Visual Studio con el componente de desarrollo de escritorio en C++ y CMake 3.20 o posterior. Ejecuta estos comandos desde la raíz del repositorio.

```powershell
cmake -S . -B build -A Win32
cmake --build build --config Release
```

Los ejecutables se guardan en `build/Release`. El runtime de C++ se enlaza de forma estática en la compilación de Release.

También puedes ejecutar ambas herramientas con `--help` desde una terminal para consultar los argumentos disponibles.
