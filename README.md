# Schnusky Natural Pitch

Filtro de voz nativo para OBS Studio que da profundidad natural a la voz y baja el pitch conservando los formantes. La voz sigue sonando como la misma persona, solo que con más cuerpo.

Parte de **SchnuskySoft** — Independent Software Lab.

## Estado

Hitos 1 (Natural Depth) y 2 (Pitch Engine) implementados, en pruebas. Consulta [`docs/specs.md`](docs/specs.md).

## Hitos

1. **Natural Depth** — EQ, saturación y dinámica, sin cambio de pitch (1.08 ms de latencia medida).
2. **Pitch Engine** — TD-PSOLA de 0 a −4 semitonos con F0 por YIN (19.3 ms de latencia total medida, ≤ 30 ms objetivo).
3. **Voice Awareness** — tratamiento distinto para vocales, consonantes y respiración.
4. **Resonance y Creative** — ajuste de formantes y modo de hasta −12 semitonos.

## Probar el DSP sin OBS

```sh
cmake -S tests -B build_tests
cmake --build build_tests --config Release
ctest --test-dir build_tests -C Release
build_tests/Release/offline-render voz.wav salida.wav --preset cinematic
```

`offline-render` corre el mismo motor que el filtro y quita su retraso, así que la salida queda alineada con la entrada para comparar A/B. Con `--bypass` da la referencia sin procesar y con `--no-pitch` solo la cadena de Natural Depth. Al terminar mide el F0 de la entrada y de la salida (dos detectores YIN iguales) e imprime el cambio de pitch real en semitonos.

## Licencia

MIT
