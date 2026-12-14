# Editor visual — Notas de diseño

![Mockup del editor](ui-mockup.png)

> Mockup de referencia. Todavía dice **GRAVITAS**; el nombre final es **Schnusky Natural Pitch**.

---

## 1. Limitación de OBS

Las propiedades de un filtro (`obs_properties_t`) solo admiten controles estándar: sliders, listas, checkboxes, botones y texto. **No se pueden incrustar widgets propios** en el panel de filtros, así que el medidor animado, la curva espectral y los botones de preset con estilo no caben ahí.

## 2. Solución: dos capas

| Capa | Dónde vive | Contenido |
|---|---|---|
| **Propiedades estándar** | Panel de filtros de OBS | Preset (lista), Depth, Resonance, Naturalness, Warmth, Presence, latencia (solo lectura) y botón **"Abrir editor"** |
| **Editor visual** | `QDialog` propio en Qt6 | El diseño del mockup completo |

El plugin funciona aunque nadie abra el editor. Las dos capas leen y escriben los mismos `obs_data_t` del filtro, así que siempre están sincronizadas.

## 3. Editor visual (Qt6)

- Ventana `QDialog` no modal, una por instancia de filtro.
- Estilo con QSS: fondo oscuro, acento verde menta, esquinas redondeadas.
- Widgets propios dibujados con `QPainter`:
  - **Medidor superior**: nivel o espectro real de la entrada y la salida. Nada decorativo.
  - **Gráfica inferior**: depende del hito (ver la sección 5).
- Presets como botones exclusivos (`QButtonGroup`).
- Sliders con valor numérico editable a la derecha.
- *Advanced DSP* colapsable. Arriba, el **motor de pitch** (Natural · PSOLA / Creativo · Stretch) y, solo en Creativo, la **ventana** (80 ms definida / 120 ms / 160 ms wider), como botones del estilo de los presets. En la gráfica de EQ, los puntos *Cuerpo* y *Presencia* se arrastran de lado para mover sus frecuencias (60–400 Hz y 1.5–8 kHz) y muestran la frecuencia. Abajo, sliders de umbral del compresor, techo del limitador, reducción de respiraciones y puerta de silencio, y botones de **Etapas** (pitch, reconocimiento, subsónico, EQ, saturación, compresor, limitador; apagada = omitida) para comparar. Todo escribe los mismos ajustes que las propiedades de OBS, que conservan sus controles.
- Se abre desde el botón de las propiedades, o con un dock opcional usando `obs-frontend-api`.

## 4. Datos en vivo sin tocar el hilo de audio

- `filter_audio` escribe niveles o bins de espectro en un **buffer lock-free (SPSC)**.
- Un `QTimer` de la UI a ~30 fps lee el último bloque disponible.
- El callback de audio **nunca** espera a la UI ni asigna memoria por ella.
- Si el editor está cerrado, no se calcula el espectro.

## 5. Qué se muestra según el hito

| Elemento del mockup | Hito 1 | Hito 2 | Hito 4 |
|---|---|---|---|
| Medidor superior | Nivel de entrada y salida | + espectro | igual |
| Presets y sliders | ✅ | ✅ | ✅ |
| Gráfica inferior | **Curva del EQ** (shelf + bell) | Curva del EQ | **Envolvente LPC con F1, F2, F3** (vista *Formantes*, por defecto; la *Curva EQ* sigue a un clic) |
| Pitch shift | Oculto | ✅ | ✅ |
| Formant shift | Oculto | Oculto | ✅ |
| F0 | Oculto | ✅ en vivo (YIN) | ✅ |
| Protección vocal | ✅ | ✅ | ✅ |

Nada se muestra con valores de ejemplo: si un dato no existe todavía, el campo no aparece.

## 6. Estructura

Las propiedades estándar siguen en `src/natural-pitch-filter.cpp` (solo se agrega el botón "Abrir editor") y los presets en `src/audio/presets.hpp`. El editor va aparte:

```
src/ui/editor/                # Opcional, se activa con ENABLE_EDITOR=ON
├── editor-dialog.cpp
├── level-meter.cpp
├── response-graph.cpp        # Curva de EQ / envolvente de formantes
├── telemetry-buffer.hpp      # Buffer SPSC audio → UI
└── style.qss
```

## 7. Plan

1. El DSP del Hito 1 funciona solo con las propiedades estándar.
2. Se agrega el editor detrás de `ENABLE_EDITOR` en CMake.
3. Se valida la compilación en Windows, macOS y Linux con Qt6 y `obs-frontend-api`.
4. Se activa por defecto cuando sea estable.

**Estado (2026-12-13):** pasos 1 y 2 hechos. El editor del Hito 1 (medidor de entrada y salida, presets, sliders, curva del EQ, protección vocal, latencia, reducción de ganancia y techo) compila con `ENABLE_EDITOR`. Los presets de CMake de este repo lo encienden para que el CI lo valide en los tres sistemas; la opción sigue en `OFF` para builds sin presets. Con el Hito 2 se agregan a la tabla el cambio de pitch (según *Depth*, o "Apagado" con el bypass) y el F0 en vivo de YIN. Con el Hito 3 se agrega "Sonido": el tipo de sonido más frecuente de los últimos ~0.2 s (vocal, nasal, fricativa, oclusiva, respiración o silencio). El espectro del medidor queda pendiente.

## 8. Riesgos

| Riesgo | Mitigación |
|---|---|
| Dependencia de Qt6 y del frontend de OBS complica la compilación | Editor opcional detrás de un flag de CMake |
| El dibujo en vivo consume CPU | 30 fps máximo; espectro solo con el editor abierto |
| La UI y las propiedades se desincronizan | Una sola fuente de verdad: `obs_data_t` del filtro |
