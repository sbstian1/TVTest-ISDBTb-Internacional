# TVTest - ISDB-Tb Internacional

Fork de **TVTest** y **LibISDB** adaptado para la norma de televisión digital terrestre **ISDB-Tb (SBTVD)** utilizada en Latinoamérica (Chile, Argentina, Brasil, Perú, Ecuador, Uruguay, etc.).
<img width="2882" height="1723" alt="Captura de pantalla 2026-12-01 150107" src="https://github.com/user-attachments/assets/2b67585b-b7ff-4932-80b9-ae64f9c7b93f" />
<img width="1962" height="1291" alt="Captura de pantalla 2026-12-01 150051" src="https://github.com/user-attachments/assets/c13a73e9-a3f8-4764-b68a-f457af7120a5" />

---

## Características y Modificaciones Implementadas

### 1. Soporte Nativo de Audio AAC-LATM / LOAS
* **Decodificación de flujo `STREAM_TYPE_MPEG4_AUDIO` (`0x11`)**: Mapeo directo y enrutamiento a través de **Fraunhofer FDK-AAC** (`TT_MP4_LOAS`).
* Downmix multicanal (3/4/5/7/8ch → 2ch) conforme a **ABNT NBR 15602-2** en transiciones de formato, propagación de discontinuidades y cambio de audio fluido entre subcanales del mismo múltiplex (TS).

### 2. Integración Completa ISDB-Tb (Canales, EPG y Metadatos)
* **Numeración virtual `Mayor.Menor`:** En el escaneo de canales (`ChannelScan`), asignación automática de canal mayor y menor (ejemplo: `7.1`, `7.2`, `7.31`) usando `ServiceID` según **ABNT NBR 15603-2**.
* **Detección 1-Seg:** Identificación automática de servicios móviles 1-Seg mediante `PartialReceptionDescriptor` (NIT) y PMT PID.
* **Géneros y Clasificación Parental (`0x55`):** Tabla completa de géneros ISDB-Tb (**ABNT NBR 15603-2**) con colores en la Guía de Programas, soporte de clasificación por edad (`L`, `+10`, `+12`, `+14`, `+16`, `+18`) y descriptores de contenido (`Drogas`, `Sexo`, `Violencia`), con persistencia en caché `EpgData`.
* **Hora local y formato 24 h en EPG / TOT:** Manejo de hora local con formato de 24 horas para transmisiones ISDB-Tb y selector de **Modo de hora EPG** en `Configuración > Guía de programas`.
* **Sistema de Alerta de Emergencias (EWBS `0xFC`):** Detección automática del descriptor `EmergencyInformationDescriptor` (`0xFC`) en la PMT, con banner de notificación de emergencia en tiempo real, registro en el log y detalle en *Información del stream*.
* **Texto `ARIBString`:** Decodificación latina (ABNT NBR 15603-2 / UTF-8) por defecto con autodetección de secuencias de escape JIS para transmisiones japonesas.
* **Subtítulos Closed Caption (CC) ISDB-Tb:** Compatible con el plugin complementario **`TVCaptionISDBTb`** (demuxer y *overlay* de subtítulos cerrados ABNT NBR 15606-1 sobre el video).

### 3. OSD y Navegación Adaptados a Latinoamérica
* **OSD de información del programa (`EventInfoOSD`):**
  * **Badge de clasificación parental** con colores oficiales (`L`, `10`, `12`, `14`, `16`, `18`) junto al título.
  * **Etiquetas de señal y metadatos:** píldoras de resolución (`HD` / `SD`), formato de audio (`5.1ch`, `Estéreo`, `Mono`, `Dual`) y género ISDB-Tb.
  * **Barra de progreso** del programa en emisión.
  * **Priorización de sinopsis** en español y portugués (`Sinopsis`, `Sinopse`, `Descripción`, `Descrição`, `Resumen`, `Resumo`).
* **Entrada directa `Mayor.Menor`:** Permite escribir subcanales con `.` o `-` (ej. `7.1`, `11.1`, `7.31`) desde teclado principal o numérico, con borrado mediante `Backspace`.
* **Valores por defecto:** OSD de programa activado al cambiar de canal (**3 segundos**), atajo **`I`** para mostrar/ocultar el OSD de programa y entrada numérica en modo **Múltiples teclas**.
* **Cargador automático de logos locales (`LogoManager`):** Carga archivos `.png` (con transparencia), `.bmp` o `.jpg` desde la carpeta `Logo\` (o `Logos\`) junto a `TVTest.exe` sin necesidad de tabla CDT ni plugins, asociándolos automáticamente por nombre del canal (`TVN.png`, `TVN HD.png`), número virtual (`7.1.png`) o `NID_SID` / `SID`. Ver [`data/Logo/LEEME.txt`](data/Logo/LEEME.txt).

### 4. Renderizadores Modernos y Captura de Imagen
* **Soporte nativo de `FrankyRenderer` (`libplacebo` + Direct3D 11):** integración completa con `put_Owner` previo a la conexión del grafo, doble clic a pantalla completa, ocultación automática de cursor y reenvío de rueda del ratón.
* **Mejoras en `MPC Video Renderer`:** enlace de ventana (`put_Owner`) antes de conectar el grafo para mayor estabilidad.
* **`TVTest_Image` y upstream:** sincronización de mejoras de recorte/captura desde `DBCTRADO/TVTest` y corrección de redimensionado en 64 bits y *stride* (`ImageResize`).

### 5. Sistema Multilenguaje Dinámico (`LanguageManager`)
* Selector de idioma integrado en el asistente de **Configuración inicial** y en `Configuración > General` (`TVTest.ini`).
* Soporte nativo *thread-safe* para 4 idiomas (`Languages/*.ini`):
  * **Español (`es-ES`)**
  * **Portugués (`pt-BR`)**
  * **Inglés (`en-US`)**
  * **Japonés (`ja-JP`)**
* Traducción dinámica de menús contextuales (preservando atajos `Texto\tAtajo`), diálogos Win32, pestañas, listas, paneles, barra de estado, pistas e idiomas de audio, OSD, guía EPG y mensajes de registro (`AddLog` / `LibISDB`).

---

## Sintonizadores y BonDrivers (Controladores)

Para que **TVTest** pueda comunicarse con tu sintonizador USB o tarjeta PCIe, se requiere una librería **BonDriver** (un archivo `.dll` junto con su correspondiente `.ini`) colocada en la misma carpeta raíz donde se encuentra `TVTest.exe`.

### Sintonizadores probados y compatibles:
* **TBS 5530** (USB DVB-S2X/S2/T2/T/C2/C/ISDB-T):
  * Funciona muy bien con **`BonDriver_BDA`** (recomendado) y también es compatible con **`BonDriver_PX_S1UD`**.
* **Sintonizadores BDA Genéricos (USB / PCI / PCIe)**:
  * Compatibles mediante **`BonDriver_BDA`** (TBS, MyGica, Geniatech, AverMedia, etc.).
* **PLEX PX-S1UD** (v1 / v2) y dongles USB basados en chips Siano / IT9135 (como **MyGica S880 / S870**):
  * Compatibles con **`BonDriver_BDA`** y de forma nativa con **`BonDriver_PX_S1UD`**.

### Enlaces de descarga recomendados:
* **[BonDriver_BDA (Releases con binarios precompilados)](https://github.com/tsukumijima/BonDriver_BDA/releases)** — Recomendado para la **TBS 5530** y sintonizadores BDA en general.  
  *(Código fuente original: [radi-sh/BonDriver_BDA](https://github.com/radi-sh/BonDriver_BDA))*
* **BonDriver_PX_S1UD**: Alternativa nativa para dongles USB ISDB-T (PX-S1UD / Siano) y compatible con la **TBS 5530**.
* **[BonDriver_Pipe](https://github.com/nns779/BonDriver_Pipe)**: Para recibir flujos TS mediante tuberías de red / streaming.

### Configuración de Frecuencias ISDB-Tb (Latinoamérica)
En Latinoamérica, las transmisiones de televisión digital abierta operan principalmente en la banda **UHF (canales 14 al 51: 473.143 MHz a 695.143 MHz)** y opcionalmente en **VHF Alto (canales 7 al 13: 177.143 MHz a 213.143 MHz)**, con un ancho de canal de **6 MHz** y un desplazamiento de frecuencia de **+1/7 MHz (+143 kHz)**.

Puedes usar como base la plantilla incluida en el repositorio (formato `BonDriver_BDA` con la tabla UHF 14–51 lista para usar):
* [`data/BonDriver_PX_S1UD.sample.ini`](data/BonDriver_PX_S1UD.sample.ini) *(renómbralo para que coincida con el nombre de tu `.dll`, por ejemplo `BonDriver_BDA.ini`)*

Ejemplo de tabla de canales UHF (`[TuningSpace00]`):
```ini
[TuningSpace00]
TuningSpaceName="UHF"
CH000=0,473.143, ,0,UHF 14
CH001=0,479.143, ,0,UHF 15
CH002=0,485.143, ,0,UHF 16
CH003=0,491.143, ,0,UHF 17
...
CH037=0,695.143, ,0,UHF 51
```

---

## Decodificadores y Renderizadores Recomendados

Para obtener la mejor calidad de imagen, estabilidad y aceleración por hardware (GPU) en video MPEG-2, H.264/AVC y H.265/HEVC, se recomienda utilizar la siguiente combinación:

* **Filtros de Decodificación:** **[LAV Filters](https://github.com/nevcairiel/lavfilters)**
  * Paquete de filtros DirectShow de código abierto basado en FFmpeg. Ofrece decodificación rápida, compatibilidad total con aceleración por hardware (D3D11 / DXVA2 copy-back) y excelente estabilidad.
  * Descargas: [LAV Filters Releases](https://github.com/nevcairiel/lavfilters/releases)

* **Renderizador de Video:** **[MPC Video Renderer](https://github.com/Aleksoid1978/VideoRenderer)** / **[FrankyRenderer](https://github.com/mryx007/FrankyRenderer)**
  * **MPC Video Renderer**: Renderizador de video moderno basado en Direct3D 11. Proporciona bajo consumo de CPU/GPU, sincronización precisa y desentrelazado de alta fidelidad para transmisiones de TV abierta ([MPC Video Renderer Releases](https://github.com/Aleksoid1978/VideoRenderer/releases)).
  * **FrankyRenderer**: Renderizador de video DirectShow (x64) de alto rendimiento impulsado por **libplacebo** y **Direct3D 11**, con soporte nativo integrado en este fork (doble clic a pantalla completa, rueda del ratón, ocultación de cursor, escalado avanzado y mapeo de tonos HDR) ([FrankyRenderer Releases](https://github.com/mryx007/FrankyRenderer/releases)).

> **Configuración en TVTest:**  
> En **Configuración > Video**, configure:
> * **Renderizador de video:** `MPC Video Renderer`, `FrankyRenderer` (o `EVR Custom Presenter`)
> * **Decodificador de video:** `LAV Video Decoder`

---

## Compilación

* **Entorno recomendado:** Visual Studio 2022 (`v143`) o Visual Studio 2026 (`v145`)
* **Arquitectura:** `x64` (recomendada) / `x86`
* **Orden de compilación:**
  1. Compilar primero **`src/LibISDB/Projects/LibISDB.sln`** (`Release | x64`)
  2. Compilar luego **`src/TVTest.sln`** (`Release | x64`)
  3. Copiar la carpeta **`data/Languages/`** junto a `TVTest.exe` para disponer de los 4 idiomas.

### Dependencias
* [DirectShow BaseClasses](https://github.com/Microsoft/Windows-classic-samples/tree/master/Samples/Win7Samples/multimedia/directshow/baseclasses)
* [Fraunhofer FDK AAC](https://github.com/mstorsjo/fdk-aac)
* [FAAD2](https://github.com/knik0/faad2)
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
Consulte [doc/License.txt](doc/License.txt) para más detalles.
