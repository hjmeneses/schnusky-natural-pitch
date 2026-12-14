# Schnusky Natural Pitch

Filtro de voz nativo para OBS Studio que da profundidad natural a la voz y baja el pitch conservando los formantes. La voz sigue sonando como la misma persona, solo que con más cuerpo.

![Espectrograma de una frase antes y después del preset Cinematic: los armónicos bajan y quedan más juntos (−2.4 semitonos medidos); abajo, el sonido que detectó en cada tramo](images/spectrogram.png)

Parte de **SchnuskySoft** — Independent Software Lab.

## Estado

Hitos 1 (Natural Depth), 2 (Pitch Engine) y 3 (Voice Awareness) implementados, en pruebas; del Hito 4, *Resonance* y el modo Creative. Consulta [`docs/specs.md`](docs/specs.md).

## Hitos

1. **Natural Depth** — EQ, saturación y dinámica, sin cambio de pitch (1.08 ms de latencia medida).
2. **Pitch Engine** — TD-PSOLA de 0 a −4 semitonos con F0 por YIN (19.3 ms de latencia total medida, ≤ 30 ms objetivo).
3. **Voice Awareness** — reconoce vocales, nasales, fricativas, oclusivas, respiraciones y silencio, y trata cada una distinto: sin cambio de pitch en S, F, P, T, K (no hay zumbido en las sibilantes), reducción de respiraciones y puerta de silencio opcionales. Sin latencia extra.
4. **Resonance y Creative** — *Resonance* baja los formantes hasta −15 % sin tocar el pitch, dentro de PSOLA y sin latencia extra (hecho); el modo Creative (Signalsmith Stretch) baja hasta −12 semitonos conservando los formantes, con ~101 ms de latencia que hay que compensar en el video. Su ventana se elige en Advanced: 80 ms (definida), 120 ms o 160 ms (efecto *wider*, ~200 ms de latencia).

## Probar el DSP sin OBS

```sh
cmake -S tests -B build_tests
cmake --build build_tests --config Release
ctest --test-dir build_tests -C Release
build_tests/Release/offline-render voz.wav salida.wav --preset cinematic
```

`offline-render` corre el mismo motor que el filtro y quita su retraso, así que la salida queda alineada con la entrada para comparar A/B. `--resonance` (0–100) mueve los formantes y `--creative` usa el motor Creative. Con `--bypass` da la referencia sin procesar, con `--no-pitch` solo la cadena de Natural Depth y con `--no-aware` todo se trata como vocal. `--breath` y `--gate` (dB) prueban la reducción de respiraciones y la puerta, y `--classes archivo.txt` escribe qué sonido detectó en cada tramo. Al terminar mide el F0 de la entrada y de la salida (dos detectores YIN iguales), imprime el cambio de pitch real en semitonos y cuánto tiempo hubo de cada sonido.

## Licencia

MIT. El modo Creative incluye [Signalsmith Stretch](https://github.com/Signalsmith-Audio/signalsmith-stretch) y [Signalsmith Linear](https://github.com/Signalsmith-Audio/linear), ambos MIT (ver `third-party/`).
