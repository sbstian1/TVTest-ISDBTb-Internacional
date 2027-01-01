# TVTest - ISDB-Tb Internacional

Fork de **TVTest** y **LibISDB** adaptado a la norma de televisión digital terrestre **ISDB-Tb (SBTVD)** utilizada en Latinoamérica (Chile, Argentina, Brasil, Perú, Ecuador, Uruguay, Paraguay, Bolivia, Costa Rica, entre otros).
<img width="2884" height="1728" alt="Captura de pantalla 2026-12-30 150117" src="https://github.com/user-attachments/assets/c3a58772-4603-40ac-b0fe-5967b96dbba8" />
<img width="2153" height="1345" alt="Captura de pantalla 2026-12-30 150033" src="https://github.com/user-attachments/assets/3161b858-f1d4-46c7-bda4-51308b1b12d4" />

---

## Características y Modificaciones Implementadas

### 1. Soporte Nativo de Audio ISDB-Tb (AAC-LATM / LOAS, FFmpeg estático y Audiodescripción)
* **Decodificación nativa de audio MPEG-4 LATM/LOAS (`0x11`) y códecs extendidos:** Tres motores seleccionables en **Configuración → Audio** sin requerir DLLs externas:
  * **FFmpeg 9.1 (`libavcodec` enlazado estáticamente, x64):** Decodifica **AAC-LATM/LOAS**, **AAC-ADTS** (con autodetección automática para canales que señalizan `0x0F` transmitiendo LOAS), **AC-3**, **E-AC-3 (Dolby Digital Plus)** y **MPEG-1/2 Layer I/II/III (MP1/MP2/MP3)**.
  * **Fraunhofer FDK-AAC:** Decodificación directa de pistas **AAC-LC**, **HE-AAC v1** (Full-Seg) y **HE-AAC v2** (1-Seg), con visualización de parámetros técnicos del descriptor AAC (`0x7C`) en *Información del stream*.
  * **FAAD2 2.11.4:** Actualizado a la última versión para pistas AAC-ADTS (con respaldo automático a FDK-AAC si el canal envía LOAS sobre `0x0F`).
* **Conversión multicanal y cambios de pista:** Reducción automática a estéreo (*downmix* 5.1/7.1 → 2.0) conforme a **ABNT NBR 15602-2**, recuperación limpia ante cortes de señal y cambio fluido de pistas o subcanales sin desincronización.
* **Audiodescripción (AD) mezclada:** Detección automática de pistas de audiodescripción con mezcla simultánea sobre el audio principal.

### 2. Integración Completa con la Norma ISDB-Tb (Canales, EPG y Señalización)
* **Numeración virtual `Mayor.Menor` y control de repetidoras (MFN):** Asignación automática de canal mayor y subcanal menor (ej. `7.1`, `7.2`, `7.31`) según **ABNT NBR 15603-2**, eliminando canales duplicados cuando una misma emisora llega desde repetidoras en frecuencias distintas (redes multifrecuencia MFN).
* **Detección automática de 1-Seg:** Identificación de señales móviles 1-Seg a partir de la señalización de red (NIT) y tabla del servicio (PMT).
* **Recuperación automática del reloj de sincronización (PCR):** Permite reproducir emisoras con señalización PCR ausente o incorrecta, evitando pantallas en negro o bloqueos de reproducción.
* **Aislamiento automático de EPG por frecuencia:** Separa automáticamente la programación de canales en distintas frecuencias UHF/VHF que comparten los mismos identificadores de fábrica (`NID`, `TSID` y `SID`), evitando que la EPG de un canal se mezcle o aparezca en otro (con respaldo persistente en `TVTest.epg`).
* **Respaldo de EPG en formato XMLTV:** Permite importar una guía externa desde un archivo local o una URL (`HTTP/HTTPS`) en **Configuración → Guía de programas EPG**, completando canales sin programación por aire sin sobrescribir la guía recibida en vivo.
* **Géneros y Clasificación por Edad (`0x55`):** Tabla completa de géneros ISDB-Tb (**ABNT NBR 15603-2**) con colores en la Guía de programas EPG, prioridad `PMT > EIT`, insignias oficiales por edad (`L`, `10`, `12`, `14`, `16`, `18`) y etiquetas de contenido (`Drogas`, `Sexo`, `Violencia`) guardadas en caché.
* **Hora local y captura rápida de EPG:** Sincronización automática con la hora oficial local mediante el descriptor de desplazamiento horario (`TOT/TDT`), formato de 24 horas, captura optimizada para guías cortas de 24–48 h (habituales en Latinoamérica) y selector de **Modo de hora EPG**.
* **Sistema de Alerta de Emergencias (EWBS):** Detección automática de alertas de emergencia (`0xFC`), con aviso visual en tiempo real, opción de cambio automático al canal de emergencia, registro de eventos y detalle en *Información del stream*.
* **Ajuste automático de relación de aspecto (`Auto-AFD`):** Interpreta la señalización AFD (*Active Format Description*) del video H.264 para adaptar automáticamente la proporción 4:3 / 16:9.
* **Codificación de texto latino y búsqueda flexible:** Soporte por defecto para **ISO/IEC 8859-15 / UTF-8** según **ABNT NBR 15603-2** (manteniendo autodetección de japonés JIS) y búsqueda de programas insensible a tildes y mayúsculas.
* **Plugins incluidos en el repositorio:**
  * **[`TVCaptionISDBTb`](plugins/TVCaptionISDBTb/):** Decodifica y muestra subtítulos cerrados (*Closed Caption*) **ABNT NBR 15606-1** sobre el video.
  * **[`sismosCL`](plugins/sismosCL/):** Muestra alertas sísmicas de Chile en tiempo real sobre el video (ventana y pantalla completa) con introducción animada del logo CSN (`INFORME SÍSMICO`), estilo *telop* NHK, aviso sonoro integrado, respaldo automático de API (`Boostr` + `Gael Cloud`) y minimapa opcional del epicentro.

### 3. OSD Moderno (5 Estilos), Logos y Navegación
* **Selector de 5 estilos de OSD** en **Configuración → OSD → Estilo**:
  * **Moderno (Oscuro)** *(predeterminado)* y **Moderno (Claro)**: Tarjetas translúcidas con efecto vidrio esmerilado, logo del canal redondeado sin marco, información técnica en vivo (`1080i`, `HE-AAC`, etc.), panel de información del programa centrado con barra de progreso y control de volumen en cápsula.
  * **Smart**: Banner de canal en degradado azul cobalto con el título del programa actual, panel EPG ancho en dos columnas con sinopsis e insignias técnicas (`HD`/`SD`, resolución, audio, clasificación por edad), barra de volumen vertical en el borde izquierdo e ícono circular al silenciar.
  * **Smart2**: Diseño minimalista en gris pizarra translúcido con numeración compacta (`11⁻¹`), distintivo `DTV` con ícono de antena, panel EPG inferior con etiquetas blancas de señal (`HD`, `16:9`, `1080i`, `HE-AAC`, `CC`) y barra vertical minimalista de volumen en el borde derecho.
  * **Clásico**: Conserva el diseño tradicional original de TVTest.
* **Escalado automático por resolución:** Los temas OSD ajustan su tamaño proporcionalmente desde **720p y 1080p hasta monitores 2K, 4K y pantallas con escala HiDPI**, con renderizado nativo ligero compatible con todos los renderizadores de video, **Windows HDR** y capturas de pantalla.
* **Sinopsis priorizada en español y portugués:** Reconoce y prioriza descripciones etiquetadas como `Sinopsis`, `Sinopse`, `Descripción`, `Descrição`, `Resumen` y `Resumo`.
* **Entrada directa `Mayor.Menor`:** Permite escribir subcanales con `.` o `-` (ej. `7.1`, `11.1`, `7.31`) desde el teclado principal o numérico con borrado mediante `Backspace`, atajo **`I`** para mostrar u ocultar la información del programa y entrada numérica en modo **Múltiple** por defecto.
* **Cargador automático de logos locales:** Carga imágenes `.png` (con transparencia), `.bmp` o `.jpg` desde la carpeta `Logo\` (o `Logos\`) junto a `TVTest.exe` sin necesidad de logos transmitidos por aire ni plugins externos, asociándolas por nombre del canal (`TVN.png`, `TVN HD.png`), número virtual (`7.1.png`) o `NID_SID` / `SID`. Más detalles en [`data/Logo/LEEME.txt`](data/Logo/LEEME.txt).
* **Indicadores en barra de estado e interfaz:** Indicador de señal RF y códec en vivo en la barra de estado, junto con visualización de logos de canal en la interfaz.

### 4. Renderizadores Modernos, Cambio de Canal Estable y Captura
* **Cambio limpio entre distintos multiplexores RF:** Vaciado automático de paquetes residuales tras resintonizar, reinicio limpio del demultiplexor y del reloj de sincronización al entrar al nuevo canal, y arranque de video H.264 siempre desde un fotograma clave válido (`SPS`/`IDR`), evitando pixelaciones y macrobloques persistentes al saltar entre frecuencias.
* **Estabilidad A/V en Windows 10/11:** Desactivación de la limitación energética en segundo plano (*Power Throttling / EcoQoS*) para evitar desincronización de audio y video cuando la ventana está minimizada o en segundo plano.
* **Soporte nativo de `FrankyRenderer` (`libplacebo` + Direct3D 11):** Integración nativa con inicialización estable de ventana, doble clic a pantalla completa, ocultación automática del cursor, control con rueda del ratón y capturas con relación de aspecto correcta en canales anamórficos.
* **Mejoras en `MPC Video Renderer`:** Inicialización más estable de la ventana de video y mejor manejo del ratón y del cursor.
* **Captura de pantalla en segundo plano (`TVTest_Image`):** El redimensionado, codificación y guardado de capturas se realiza en un hilo de baja prioridad para evitar tirones durante la reproducción, junto con correcciones de alineación de imagen y memoria en 64 bits.

### 5. Sistema Multilenguaje Dinámico
* Selector de idioma integrado en el asistente de **Configuración inicial** y en **Configuración → General** (`TVTest.ini`).
* Soporte nativo para **4 idiomas completos** (`Languages/*.ini`):
  * **Español (`es-ES`)**
  * **Portugués (`pt-BR`)**
  * **Inglés (`en-US`)**
  * **Japonés (`ja-JP`)**
* Traducción completa de menús contextuales (preservando atajos de teclado), cuadros de diálogo, pestañas, listas, paneles, barra de estado, pistas e idiomas de audio, temas OSD, guía EPG y mensajes del registro.

---

## Sintonizadores y BonDrivers (Controladores)

Para que **TVTest** se comunique con un sintonizador USB o PCIe, requiere una librería **BonDriver** (archivo `.dll` junto con su `.ini`) en la misma carpeta donde se encuentra `TVTest.exe`.

### Sintonizadores probados y compatibles
* **TBS 5530** (USB DVB-S2X/S2/T2/T/C2/C/ISDB-T):
  * Funciona muy bien con **`BonDriver_BDA`** (recomendado) y también es compatible con **`BonDriver_PX_S1UD`**.
* **Sintonizadores BDA Genéricos (USB / PCI / PCIe):**
  * Compatibles mediante **`BonDriver_BDA`** (TBS, MyGica, Geniatech, AverMedia, etc.).
* **PLEX PX-S1UD** (v1 / v2) y sintonizadores USB con chips Siano / IT9135 (como **MyGica S880 / S870**):
  * Compatibles con **`BonDriver_BDA`** y de forma nativa con **`BonDriver_PX_S1UD`**.

### Enlaces de descarga recomendados
* **[BonDriver_BDA (Releases con binarios precompilados)](https://github.com/tsukumijima/BonDriver_BDA/releases)** — Recomendado para **TBS 5530** y sintonizadores BDA en general.  
  *(Código fuente original: [radi-sh/BonDriver_BDA](https://github.com/radi-sh/BonDriver_BDA))*
* **BonDriver_PX_S1UD**: Alternativa nativa para sintonizadores USB ISDB-T (PX-S1UD / Siano) y compatible con **TBS 5530**.
* **[BonDriver_Pipe](https://github.com/nns779/BonDriver_Pipe)**: Para recibir flujos TS externos desde otras aplicaciones o por red mediante entrada de tubería local (*named pipe*).

### Configuración de Frecuencias ISDB-Tb (Latinoamérica)
En Latinoamérica, la televisión digital abierta opera principalmente en **UHF (canales 14 al 51: 473.143 MHz a 695.143 MHz, con el canal 37 reservado para radioastronomía)** y opcionalmente en **VHF Alto (canales 7 al 13: 177.143 MHz a 213.143 MHz)**, con un ancho de canal de **6 MHz** y un desplazamiento de frecuencia de **+1/7 MHz (+142.857 kHz)**.

TVTest incluye un **Asistente de sintonizador BDA (ISDB-Tb)** integrado para detectar tu sintonizador en Windows y generar la configuración automáticamente; también puedes usar como base la plantilla incluida en el repositorio (formato `BonDriver_BDA` con las tablas UHF 14–51 y VHF 7–13 listas para usar):
* [`data/BonDriver_BDA.sample.ini`](data/BonDriver_BDA.sample.ini) *(renómbralo a `BonDriver_BDA.ini`, o al nombre que corresponda a tu `.dll`)*

Ejemplo de tabla de canales UHF (`[TuningSpace00]`):
```ini
[TuningSpace00]
TuningSpaceName="UHF"
CH000=0,473.143, ,0,UHF 14
CH001=0,479.143, ,0,UHF 15
CH002=0,485.143, ,0,UHF 16
CH003=0,491.143, ,0,UHF 17
...
; Canal UHF 37 (608-614 MHz) reservado para radioastronomía
CH022=0,605.143, ,0,UHF 36
CH023=0,617.143, ,0,UHF 38
...
CH036=0,695.143, ,0,UHF 51
```

---

## Decodificadores y Renderizadores Recomendados

Para obtener la mejor calidad de imagen, estabilidad y aceleración por hardware (GPU) en video MPEG-2, H.264/AVC y H.265/HEVC, se recomienda la siguiente combinación:

* **Decodificador de Video:** **[LAV Filters](https://github.com/nevcairiel/lavfilters)**
  * Paquete de filtros DirectShow de código abierto basado en FFmpeg, con decodificación rápida, aceleración por hardware (`D3D11` / `DXVA2 Copy-Back`) y excelente estabilidad.
  * Descargas: [LAV Filters Releases](https://github.com/nevcairiel/lavfilters/releases)

* **Renderizador de Video:** **[MPC Video Renderer](https://github.com/Aleksoid1978/VideoRenderer)** o **[FrankyRenderer](https://github.com/mryx007/FrankyRenderer)**
  * **MPC Video Renderer**: Renderizador moderno basado en Direct3D 11 con bajo consumo, sincronización precisa y desentrelazado de alta calidad para TV en vivo ([MPC Video Renderer Releases](https://github.com/Aleksoid1978/VideoRenderer/releases)).
  * **FrankyRenderer**: Renderizador DirectShow (x64) impulsado por **libplacebo** y **Direct3D 11**, con escalado avanzado, manejo de HDR (*tone mapping*) y soporte nativo en este fork ([FrankyRenderer Releases](https://github.com/mryx007/FrankyRenderer/releases)).

> **Configuración recomendada en TVTest:**  
> En **Configuración → Video**, selecciona:
> * **Renderizador de video:** `MPC Video Renderer`, `FrankyRenderer` (o `EVR Custom Presenter`)
> * **Decodificador de video:** `LAV Video Decoder`

---

## Compilación

* **Entorno recomendado:** Visual Studio 2022 (`v143`) *(compatible también con Visual Studio 2019 `v142` y Visual Studio 2026 `v145`)*
* **Arquitectura:** `x64` *(recomendada y objetivo principal de los lanzamientos)* / `x86`
* **Orden de compilación:**
  1. Compilar primero **`src/LibISDB/Projects/LibISDB.sln`** (`Release | x64`)
  2. Compilar luego **`src/TVTest.sln`** (`Release | x64`)
  3. *(Opcional)* Compilar los plugins en **`plugins/TVCaptionISDBTb/`** y **`plugins/sismosCL/`** y copiar los archivos `.tvtp` resultantes en la carpeta `Plugins\`
  4. Copiar la carpeta **`data/Languages/`** junto a `TVTest.exe` para disponer de los 4 idiomas.

### Dependencias
* [DirectShow BaseClasses](https://github.com/Microsoft/Windows-classic-samples/tree/master/Samples/Win7Samples/multimedia/directshow/baseclasses)
* [FFmpeg 9.1 (`libavcodec` / `libavutil` estático, LGPLv2.1)](https://ffmpeg.org/)
* [Fraunhofer FDK AAC](https://github.com/mstorsjo/fdk-aac)
* [FAAD2 2.11.4](https://github.com/knik0/faad2)
* [libmad](http://www.underbit.com/products/mad/)
* [liba52](https://liba52.sourceforge.net/)
* [libjpeg](https://www.ijg.org/)
* [libpng](https://libpng.org/)
* [zlib](https://zlib.net/)

---

## Nota Original del Proyecto / Original Notice

> デジタル放送汎用視聴プログラム実装研究資料(略称 TVTest)は、パーソナルコンピュータ上において、デジタル放送の視聴を行うプログラムの実装を研究する目的で頒布される研究資料です。  
> CAS 処理は実装されていないため、一般のテレビ放送(有料/暗号化放送)を視聴することはできません。

---

## Licencia

Este proyecto se distribuye bajo la licencia **GNU General Public License v2.0 or later (GPL-2.0-or-later)**.  
Consulta [doc/License.txt](doc/License.txt) para más detalles.
