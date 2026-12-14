# Schnusky Natural Pitch — Especificación

Plugin nativo de OBS Studio para dar profundidad a la voz en tiempo real. No es un cambiador de voz: es un **modelador de características vocales**. La voz debe seguir sonando como la misma persona, pero con más cuerpo y, si se quiere, un registro más grave.

---

## 1. Principios

1. **Voz humana monofónica únicamente.** No se busca procesar música ni audio arbitrario.
2. **La latencia es una característica del producto.** Cada modo declara su latencia y la muestra en la interfaz.
3. **Primero lo que no tiene latencia.** La profundidad percibida (EQ, saturación, dinámica) se entrega antes que el cambio de pitch.
4. **Interfaz sencilla.** Pocos controles macro; los parámetros DSP quedan ocultos en *Advanced*.
5. **Nada bloqueante en el callback de audio.** Sin asignaciones de memoria, sin E/S de disco, sin mutex dentro de `filter_audio`.
6. **Sin GPU, sin IA, sin internet.**

---

## 2. Objetivos técnicos

| Característica | Objetivo |
|---|---|
| Lenguaje | C++20 |
| Plataformas | Windows, macOS, Linux |
| Frecuencia de muestreo | 44.1 kHz y 48 kHz |
| Canales | Entrada mono o estéreo → procesamiento en mono → salida duplicada |
| Latencia, modo Natural Depth | ≤ 2 ms |
| Latencia, modo Pitch (PSOLA) | ≤ 30 ms objetivo, ≤ 40 ms máximo aceptable |
| Latencia, modo Creative (Stretch) | Sin límite estricto; se informa al usuario |
| Rango de pitch natural | 0 a −4 semitonos |
| Rango de pitch creativo | hasta −12 semitonos |
| Memoria | Preasignada en `create` / `update`, nunca en `filter_audio` |
| Licencia | MIT (compatible con dependencias MIT) |

### 2.1 Latencia y lip sync

OBS **no ofrece un mecanismo para que un filtro de audio informe su latencia**. Por eso:

- El plugin muestra en sus propiedades la latencia actual en ms (solo lectura).
- La documentación explica cómo compensarla con *Sync Offset* del audio o con un retraso de video.
- Por debajo de ~40 ms de retraso del audio respecto al video, el desfase suele ser imperceptible.

---

## 3. Hitos

### Hito 1 — Natural Depth (sin cambio de pitch)

Profundidad percibida sin tocar la frecuencia fundamental.

**Cadena:**

```
Entrada → Downmix mono → HPF subsónico → Low shelf (cuerpo)
       → Bell de presencia → Saturación suave (2× sobremuestreo)
       → Compresor → Limitador de salida → Upmix → Salida
```

**Componentes:**

| Componente | Implementación |
|---|---|
| Filtro subsónico | Biquad HPF, 60–80 Hz |
| Cuerpo | Biquad low shelf, 100–250 Hz, dependiente de *Depth* |
| Presencia | Biquad bell, 2–5 kHz, dependiente de *Presence* |
| Calidez | Soft clipping (tanh o polinómico) con sobremuestreo 2× mediante filtros de medio banda IIR polifásicos (all-pass). Nada de FIR de fase lineal: su retardo de grupo se comería el presupuesto de 2 ms |
| Dinámica | Compresor feed-forward con detector RMS |
| Protección | Limitador de picos en la salida |

**Criterio de salida:**

- Latencia ≤ 2 ms medida.
- Sin clics al mover cualquier control (parámetros suavizados).
- Presets *Natural*, *Broadcaster*, *Cinematic* funcionales.
- Prueba A/B ciega con al menos 3 voces distintas, con preferencia por el procesado.

**Este hito ya es publicable como v0.1.**

---

### Hito 2 — Pitch Engine (TD-PSOLA)

Bajar el pitch de 0 a −4 semitonos conservando los formantes.

**Cadena:**

```
Entrada → Downmix mono → Ring buffer de análisis
       → Detector de F0 (YIN) → Marcas de pitch (épocas)
       → TD-PSOLA → [Cadena de Natural Depth] → Salida
```

**Detalles:**

- **YIN** con ventana mínima de 2 periodos del F0 más bajo permitido. F0 mínimo configurable: 70 Hz por defecto (≈ 28 ms de ventana a 48 kHz).
- **El análisis no suma latencia.** YIN trabaja sobre el historial (audio ya recibido) y su estimación se aplica al grano actual: el F0 cambia lento comparado con un periodo. La ventana de YIN y el lookahead de PSOLA se superponen; no se suman.
- **Presupuesto de latencia:** solo el medio grano de PSOLA es lookahead, o sea un periodo del F0 mínimo (≈ 14.3 ms a 70 Hz), más el margen del ring buffer para bloques de OBS. Total esperado ≈ 15–20 ms. Si YIN tuviera que ir adelantado (ventana centrada en el grano), serían ≈ 43 ms: por eso se descarta.
- **Marcas de pitch** sincronizadas con el pico de energía de cada periodo para evitar fase rota.
- **TD-PSOLA**: granos de 2 periodos con ventana Hann, recolocados al nuevo periodo. Los formantes se conservan de forma natural.
- **Segmentos no sonoros**: pasan sin transformación, con la misma latencia que la ruta procesada.
- **Compensación de latencia fija**: ruta seca y ruta procesada siempre alineadas para permitir crossfades.

**Implementación (2026-12-13):**

- Latencia del pitch: 1.25 periodos del F0 mínimo + 16 muestras (un periodo porque el grano empieza medio grano antes de su centro, más un cuarto para buscar el pico de la marca). Con 70 Hz: 873 muestras a 48 kHz; total del filtro 926 muestras = **19.3 ms** (también a 44.1 kHz).
- YIN sobre una copia diezmada a ~12 kHz (filtro Butterworth de 4.º orden a 1.2 kHz), refinado a frecuencia completa con interpolación parabólica; una estimación cada ~5 ms. Sonoridad con histéresis (d′ < 0.20 entra, > 0.35 sale) y compuerta a −55 dBFS. Seguimiento de octava: un salto a ~2× o ~½ del periodo anterior se descarta si el mínimo cercano al periodo anterior es casi igual de bueno.
- Marcas en el pico de polaridad fija (la que domina al iniciar cada tramo sonoro) para que no alternen entre el pico positivo y el negativo. El periodo de cada marca se recalcula centrado en ella (marca siguiente − marca anterior, entre dos): el periodo de YIN llega ~14 ms tarde en voces que suben o bajan.
- Al empezar un tramo sonoro, las marcas de la rejilla sorda que todavía no usó ningún grano se rehacen como sonoras; si no, cada vocal empezaría sin desplazar.
- Medido con `offline-render` (cuadros estables): voz TTS femenina de ~211 Hz −0.97 / −2.45 / −3.96 st para *Depth* 35 / 70 / 100 %; voz TTS masculina de ~90 Hz −0.80 / −2.28 / −3.78 st (su entonación baja casi todo el tiempo y el seguimiento va ~0.1 st atrás en glissandos rápidos). Los formantes F1 y F2 se mueven menos de 4 % en voces sintéticas.

**Criterio de salida:**

- Latencia ≤ 30 ms a 48 kHz con F0 mínimo de 70 Hz.
- Sin artefactos metálicos audibles a −2 semitonos en voces de 90 a 200 Hz.
- El error de F0 (comparado con un detector offline de referencia) se mantiene bajo en el corpus de prueba.
- Latencia real visible en las propiedades del filtro.

---

### Hito 3 — Voice Awareness

Procesar distinto cada tipo de sonido.

| Sonido | Tratamiento |
|---|---|
| Vocales | Pitch + formantes + cadena completa |
| M, N | Pitch con resonancia controlada |
| S, F, SH | Sin pitch; solo dinámica y presencia moderada |
| P, T, K | Protección de transitorios; sin pitch |
| Respiración | Sin pitch; nivel atenuado opcional |
| Silencio | Sin transformación; puerta suave opcional |

**Detector de sonoridad:**

- Periodicidad de YIN (valor del mínimo de la función de diferencia).
- Energía por bandas (graves contra 4–8 kHz).
- Tasa de cruces por cero.
- Histéresis y transiciones con crossfade de 5–10 ms.

**Criterio de salida:**

- Sin "zumbido" ni pitch fantasma en sibilantes.
- Sin cambios de estado audibles en transiciones vocal ↔ consonante.

---

### Hito 4 — Resonance y Creative

**Resonance (tracto vocal más largo):**

- Desplazamiento de formantes independiente del pitch, de 0 a −15 %.
- Implementación: envolvente LPC o cepstral sobre los granos PSOLA, con warping de frecuencia.
- Rango limitado a propósito para no salirse de lo natural.

**Modo Creative (hasta −12 semitonos):**

- Motor alternativo: [Signalsmith Stretch](https://github.com/Signalsmith-Audio/signalsmith-stretch) (MIT).
- Latencia reportada con `inputLatency() + outputLatency()` y mostrada al usuario.
- Formantes con `setFormantFactor` / `setFormantBase` usando el F0 de YIN.
- Advertencia en la interfaz: "Modo con latencia alta; compensa el video".

**Criterio de salida:**

- *Resonance* al 25 % mejora la profundidad percibida sin sonar nasal ni "de gigante".
- El modo Creative es estable con −12 semitonos sin cortes.

---

## 4. Interfaz

Dos capas: propiedades estándar de OBS (siempre disponibles) y un editor visual opcional en Qt6. El diseño, el mockup y las limitaciones están en [`ui-editor.md`](ui-editor.md).

### 4.1 Controles principales

| Control | Rango | Por defecto | Qué hace |
|---|---|---|---|
| **Preset** | Natural / Broadcaster / Cinematic / Dark Voice | Natural | Carga una combinación de valores |
| **Depth** | 0–100 % | 35 % | Cuerpo y pitch (este último desde el Hito 2) |
| **Resonance** | 0–100 % | 25 % | Carácter del tracto vocal (desde el Hito 4) |
| **Naturalness** | 0–100 % | 90 % | Protección del timbre y de las consonantes |
| **Warmth** | 0–100 % | 15 % | Saturación armónica |
| **Presence** | 0–100 % | 50 % | Claridad e inteligibilidad |
| **Latencia** | solo lectura | — | ms agregados por el modo actual |

### 4.2 Mapeo de *Depth*

| Depth | Pitch | Low shelf |
|---|---|---|
| 0 % | 0 st | 0 dB |
| 35 % | −1 st | +3 dB |
| 70 % | −2.5 st | +5 dB |
| 100 % | −4 st | +6 dB |

Pitch con interpolación logarítmica; ganancias con interpolación lineal en dB.

### 4.3 Advanced DSP (colapsado)

- F0 mínimo / máximo
- Motor de pitch: PSOLA / Stretch
- Frecuencias de shelf y bell
- Umbral, ratio y tiempos del compresor
- Bypass por etapa (para depuración)

---

## 5. Integración con OBS

- Tipo: `OBS_SOURCE_TYPE_FILTER` con `OBS_SOURCE_AUDIO`.
- Procesamiento en `filter_audio(void *data, struct obs_audio_data *audio)`.
- El tamaño del bloque de OBS no es fijo para el motor; se usa un ring buffer interno con latencia constante.
- `update` recalcula coeficientes y preasigna buffers; `filter_audio` solo lee parámetros atómicos.
- Parámetros suavizados por muestra para evitar zipper noise.
- Reset de estado al cambiar la frecuencia de muestreo o el modo.

---

## 6. Estructura del repositorio

```
schnusky-natural-pitch/
├── CMakeLists.txt
├── LICENSE
├── README.md
├── src/
│   ├── plugin-main.cpp
│   ├── natural-pitch-filter.cpp
│   ├── audio/
│   │   ├── ring-buffer.hpp
│   │   ├── smoothed-param.hpp
│   │   ├── biquad.hpp
│   │   ├── saturator.cpp
│   │   ├── compressor.cpp
│   │   ├── limiter.cpp
│   │   ├── pitch-detector-yin.cpp
│   │   ├── voicing-detector.cpp
│   │   ├── psola-shifter.cpp
│   │   ├── formant-warper.cpp
│   │   ├── stretch-shifter.cpp
│   │   └── voice-engine.cpp
│   └── ui/
│       ├── properties.cpp
│       └── presets.cpp
├── third-party/
│   └── signalsmith-stretch/      # Solo desde el Hito 4
├── tests/
│   ├── dsp/                      # Pruebas unitarias offline
│   ├── latency/                  # Medición por impulso
│   ├── realtime/                 # Detector de asignaciones en el callback
│   └── audio-samples/            # Corpus de voces (con permiso)
├── tools/
│   └── offline-render/           # CLI: WAV de entrada → WAV procesado
└── docs/
    ├── specs.md
    ├── dsp-architecture.md
    └── latency-and-lipsync.md
```

`tools/offline-render` es clave: permite iterar el DSP y hacer pruebas A/B sin abrir OBS.

---

## 7. Pruebas

| Tipo | Qué valida |
|---|---|
| Unitarias DSP | Respuesta de biquads, precisión de YIN con senoidales y voces sintéticas |
| Latencia | Impulso de entrada → posición en la salida, por modo |
| Tiempo real | Ninguna asignación ni bloqueo dentro de `filter_audio` |
| Estabilidad | 1 hora con ruido, silencio y voz; sin NaN, denormales ni deriva |
| Escucha | A/B ciega contra la voz original y contra un pitch shifter convencional |

---

## 8. Fuera de alcance

- Voces polifónicas, música, coros.
- Conversión de género o "voz de otra persona".
- Modelos de IA o procesamiento en GPU.
- Host de VST/AU.
- Un motor DSP propio general; PSOLA ya es el motor propio para voz.

---

## 9. Riesgos

| Riesgo | Mitigación |
|---|---|
| Errores de octava en YIN | Límites de F0 configurables y seguimiento con histéresis |
| Voces muy graves (< 70 Hz) suben la latencia | F0 mínimo configurable; advertencia en Advanced |
| El desfase de lip sync molesta | Latencia visible y guía de compensación |
| Artefactos de PSOLA en transiciones rápidas | Detector de sonoridad y crossfades (Hito 3) |
