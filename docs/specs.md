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

**Implementación (2026-12-14):**

- `VoicingDetector` clasifica la entrada en cuadros de 2.5 ms con una ventana de 10 ms: energía contra el nivel de habla (sube rápido, baja 2 dB/s), proporción bajo 400 Hz, proporción en 4–8 kHz, cruces por cero ponderados por energía, ataques (+15 dB contra los 15 ms anteriores) y la sonoridad de YIN.
- Reglas: silencio < nivel − 38 dB; oclusiva = ataque ruidoso (se mantiene 15 ms); ruidoso (cruces > 2 kHz o > 20 % en 4–8 kHz) = fricativa; bajo, sin pitch y con cruces > 1 kHz = respiración; murmullo (> 70 % bajo 400 Hz y cruces < 450 Hz) entre 5 y 22 dB bajo el habla = nasal; lo demás, vocal. Un cambio de clase tiene que durar dos cuadros (5 ms), salvo la oclusiva.
- **Sin latencia extra:** el clasificador ve la entrada y la cadena procesa la muestra de hace 18 ms (la latencia de PSOLA), así que cada transición empieza antes del borde: 3 ms antes para EQ, saturación, compresor y ganancia (fundido de 3 ms) y 8 ms antes para el bloqueo del pitch (fundido de 8 ms de PSOLA).
- Tratamiento (con *Naturalness* al 100 %; a 0 % todo se trata como vocal): nasal = mitad de cuerpo; fricativa = sin pitch, cuerpo ni saturación y mitad de realce de presencia; oclusiva = igual y el detector del compresor la oye a ¼ para que el golpe no hunda la vocal siguiente; respiración = igual que fricativa más la reducción elegida; silencio = sin saturación más la puerta elegida. Reducción de respiraciones (0–24 dB) y puerta de silencio (0–30 dB) están en *Advanced*, apagadas por defecto.
- Medido con `offline-render` en voz TTS (*Dark Voice*): cuadros con cambio de pitch dentro de fricativas, oclusivas o respiraciones, de 73 de 372 a 1 (voz femenina) y de 12 de 321 a 1 (masculina). El cambio en vocales estables no se mueve (−2.45 / −2.25 st con *Cinematic*). En voces sintéticas: una sibilante sobre un zumbido que YIN llama sonoro sale igual a la entrada (−42 dB de diferencia; sin el reconocimiento, +2 dB).

**Criterio de salida:**

- Sin "zumbido" ni pitch fantasma en sibilantes.
- Sin cambios de estado audibles en transiciones vocal ↔ consonante.

---

### Hito 4 — Resonance y Creative

**Resonance (tracto vocal más largo):**

- Desplazamiento de formantes independiente del pitch, de 0 a −15 %.
- Implementación: envolvente LPC o cepstral sobre los granos PSOLA, con warping de frecuencia.
- Rango limitado a propósito para no salirse de lo natural.

**Implementación de Resonance (2026-12-14):**

- Dentro de los granos de PSOLA, sin etapa nueva: cada grano sonoro lee la fuente comprimida alrededor de su marca por el factor de formantes (interpolación cúbica) y la estira al largo del grano. La envolvente espectral se escala por ese factor y el espaciado de los granos, que fija el pitch, no cambia. Como se acorta lo que se lee de la fuente en vez de alargar el grano, **no agrega latencia** (sigue en 19.29 ms).
- *Resonance* 0–100 % = formantes ×1 a ×0.85, lineal. Solo en granos sonoros: fricativas, oclusivas, respiraciones y silencio salen intactos (el veto del Hito 3 también la apaga). El bypass del pitch apaga también la resonancia.
- Presets: Natural 25 %, Broadcaster 30 %, Cinematic 45 %, Dark Voice 60 %.
- Medido en vocal sintética (110 Hz, F1 700 / F2 1200 Hz): con ×0.85, F1 ×0.852–0.855 y F2 ×0.860, sin y con −2.5 st; F0 dentro de 0.1 %; nivel dentro de 1 dB. En voz TTS, la envolvente promedio de todo el habla se mueve ×0.895 (femenina) y ×0.910 (masculina) con 100 %; menos que ×0.85 porque las consonantes no se tocan.

**Implementación del modo Creative (2026-12-14):**

- *Advanced* → **Motor de pitch**: Natural (PSOLA) o Creativo (Signalsmith Stretch 1.3.2 + Signalsmith Linear 0.6.6, MIT, en `third-party/`, solo encabezados y la FFT portable). En Creativo, *Depth* llega al triple: 0 / −3 / −7.5 / −12 st.
- Bloque de 80 ms y salto de 20 ms (el preset de la librería usa 120 / 30 ms: ~50 ms más sin ganancia audible en voz), cálculo repartido entre muestras. **Latencia total 101.08 ms**, mostrada en las propiedades con el aviso "modo con latencia alta; compensa el video" y en el editor.
- Formantes: `setFormantFactor(Resonance, compensatePitch = true)` y `setFormantBase` con el F0 de YIN (la librería lo pide como fracción de la frecuencia de muestreo, no en Hz). PSOLA sigue corriendo neutro para que YIN alimente al clasificador y a la base de formantes; el clasificador usa el retraso del motor activo.
- Cambiar de motor en vivo: 10 ms de fundido de salida, cambio con reinicio de ambos motores y 10 ms de entrada (la latencia cambia, no se puede mezclar).
- Medido: −7.50 / −12.00 st exactos en vocal sintética y en voz TTS (femenina 211 Hz y masculina 90 Hz); envolvente promedio de la voz ×0.99 con Resonance 0 y ×0.88–0.90 con 60 %. En vocal sintética de 180 Hz, F2 queda +11 % (la librería estima la envolvente con armónicos muy separados). 8 cambios de motor sobre un tono: paso máximo 0.0087 (un tono de 200 Hz da 0.0065).
- **Ventana del modo Creativo** (Advanced, solo visible en Creativo): 80 ms (definida, 101 ms de latencia, por defecto), 120 ms (151 ms) o 160 ms (201 ms). Salto = ¼ de la ventana. Escuchado con voz real (~98 Hz): 80 ms suena bien; 160 ms da un efecto *wider*, más abierto y con algo de espacio, inusual pero no malo. Las tres instancias de Stretch se preparan en `prepare()` y el cambio en vivo usa el mismo fundido que el cambio de motor. El historial del clasificador de sonidos subió a 240 ms para cubrir la ventana más larga.
- Ojo al probar: con voces TTS el Creativo suena "cuadrado" (su onda es muy regular); juzgarlo con voz real.
- **Gráfica de formantes en el editor (2026-12-14):** vista *Formantes* (por defecto) junto a *Curva EQ*. El audio deja las últimas muestras de entrada y salida en un anillo sin bloqueo (`SampleTap`, átomos relajados, solo con el editor abierto); la interfaz, ~10 veces por segundo y solo con voz sonora, toma 40 ms, filtra y diezma a ~11 kHz, aplica pre-énfasis 0.97 y Hamming, LPC de orden 12–16 (Levinson-Durbin) y dibuja la envolvente 0–5 kHz de la salida (verde, con F1–F3) sobre la de la entrada (punteada). En pausas queda la última, atenuada. Medido en vocales sintéticas: F1–F3 dentro de 5 % con F0 de 100–120 Hz; con F0 210 Hz y F1 300 Hz, F1 sale +17–22 % (el LPC se inclina al armónico cercano cuando F1 < 2·F0, límite conocido del método). Resonance 100 % se ve como F1 ×0.84 y F2 ×0.86.
- Con esto el Hito 4 queda completo.

**Modo Creative (hasta −12 semitonos):**

- Motor alternativo: [Signalsmith Stretch](https://github.com/Signalsmith-Audio/signalsmith-stretch) (MIT).
- Latencia reportada con `inputLatency() + outputLatency()` y mostrada al usuario.
- Formantes con `setFormantFactor` / `setFormantBase` usando el F0 de YIN.
- Advertencia en la interfaz: "Modo con latencia alta; compensa el video".

**Criterio de salida:**

- *Resonance* al 25 % mejora la profundidad percibida sin sonar nasal ni "de gigante".
- El modo Creative es estable con −12 semitonos sin cortes.

---

### Hito 5 — Entonación, A/B y escucha previa

**Entonación (melodía del habla):**

Escala cuánto sube y baja la voz alrededor de su propio tono central, sin mover el centro. Por debajo de 1× la voz suena más calmada y segura (locutor, narrador); por encima, más expresiva. No cambia quién habla: el centro y los formantes son los mismos, solo la melodía se aplana o se abre.

- **Centro:** promedio en escala logarítmica del F0 de YIN en tramos sonoros, con constante de tiempo de ~3 s; arranca con el primer segundo de voz y no se mueve en pausas ni consonantes.
- **Por grano de PSOLA:** `F0' = centro · (F0 / centro)^k`, y el ratio del grano es `(F0' / F0) · ratio de Depth`. Así *Depth* sigue bajando todo el registro y *Entonación* actúa encima. YIN y las marcas ya existen: **no suma latencia**.
- **Rango 0.6–1.4×** (1× = sin cambio), limitado a propósito: más allá deja de sonar a la misma persona (aplanado total = voz de robot; abierto de más = actuado). La corrección por grano se limita además a ±3 st.
- **Veto del Hito 3:** en fricativas, oclusivas y respiraciones no hay F0 fiable; ahí el ratio es el de *Depth* solo.
- **Motor Creativo:** Stretch cambia la transposición por bloque (cada 20–40 ms), demasiado lento para seguir la melodía sílaba por sílaba. En Creativo, *Entonación* se oculta y vale 1×.
- **Presets:** Natural 1.0×, Broadcaster 0.85×, Cinematic 0.8×, Dark Voice 0.85×. Valores de partida; se ajustan de oído con la voz real del usuario.
- Va en *Advanced* (la interfaz principal se queda con sus cinco macros) y en el editor, donde la vista de formantes puede mostrar la curva de F0 de entrada contra la de salida.

**A/B con atajo:**

- Atajo de OBS **Natural Pitch: A/B** que cambia entre voz procesada y original **sin cambiar la latencia** (la ruta seca alineada ya existe para los fundidos), con fundido de 10 ms. Para comparar en vivo sin que se mueva el lip sync.

**Grabar 5 s y escuchar (editor):**

Escucharse en vivo con retraso engaña: el oído mezcla la voz por el cráneo con la procesada. El editor graba 5 s de la salida y los reproduce, para juzgar el sonido como lo oye el público.

- Anillo de 5 s en el `SampleTap` del editor, reservado al abrir el editor, no en el callback.
- Reproducción desde el hilo de la interfaz por la salida de audio predeterminada del sistema; no pasa por OBS ni por la transmisión.
- Botones *Grabar 5 s*, *Escuchar* y *Escuchar original* (la entrada alineada, para comparar).

**Criterio de salida:**

- Con *Entonación* 1×, la salida es idéntica a la del Hito 4 (misma ruta, ratio sin cambio).
- En voz sintética con entonación conocida (±3 st alrededor de 120 Hz), 0.8× deja ±2.4 st y el centro se mueve menos de 0.1 st.
- Sin clics al mover *Entonación* en vivo ni al usar el atajo A/B.
- Preset *Broadcaster* con 0.85× aprobado de oído con la voz real del usuario (no con TTS).

La idea de la entonación, la de escucharse grabado y la del A/B con atajo vienen de [Xyron Voice Changer](https://github.com/Xyronb1/Xyron-Voice-Changer) (Apache-2.0). Solo se toman las ideas; el código es propio.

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
- Entonación 0.6–1.4× (desde el Hito 5; solo con PSOLA)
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
| Una vocal clasificada como respiración pierde el pitch | La respiración exige silencio de YIN y cruces > 1 kHz; la reducción de respiraciones viene apagada |
| *Entonación* sigue un error de octava de YIN y la voz pega un salto | Corrección por grano limitada a ±3 st; el seguimiento de octava ya descarta saltos a 2× o ½ |
| El centro arranca mal en el primer segundo y la primera frase se mueve | El centro no corrige hasta tener 1 s de voz sonora; antes, *Entonación* vale 1× |
| El Qt de OBS no trae Qt Multimedia para *Escuchar* | Reproducir con la API de audio del sistema (WASAPI, CoreAudio, PulseAudio/PipeWire) desde el editor |
