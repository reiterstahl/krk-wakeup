<p align="center">
  <img src="assets/app-icon.png" alt="Ícono de KRK Wakeup" width="96" height="96">
</p>

<p align="center">
  <a href="README.md">Español</a> · <a href="README.en.md">English</a>
</p>

<p align="center">
  <a href="LICENSE"><img alt="MIT License" src="https://img.shields.io/badge/License-MIT-yellow?style=flat-square"></a>
  <img alt="Windows 11 x64" src="https://img.shields.io/badge/Windows_11-x64-0078D4?style=flat-square&logo=windows11&logoColor=white">
  <img alt="C++17" src="https://img.shields.io/badge/C%2B%2B-17-00599C?style=flat-square&logo=cplusplus&logoColor=white">
  <img alt="Win32" src="https://img.shields.io/badge/UI-Win32-202526?style=flat-square&logo=windows11&logoColor=white">
  <img alt="WASAPI" src="https://img.shields.io/badge/Audio-WASAPI-202526?style=flat-square&logo=windows11&logoColor=white">
  <img alt="CMake" src="https://img.shields.io/badge/Build-CMake-064F8C?style=flat-square&logo=cmake&logoColor=white">
  <img alt="GitHub Actions" src="https://img.shields.io/badge/CI-GitHub_Actions-2088FF?style=flat-square&logo=githubactions&logoColor=white">
</p>

**KRK Wakeup** es una utilidad pequeña para Windows que envía una señal de audio breve a una salida elegida por el usuario. Nació para evitar que unos KRK GoAux 3 conectados por RCA a un SMSL SU-1 entren en reposo durante pausas largas.

> **Estado:** v0.5.1 en `main`, **en prueba física**; la última versión publicada en [Releases](https://github.com/reiterstahl/krk-wakeup/releases) es v0.4.2. Con v0.4.2 los GoAux volvieron a apagarse de vez en cuando con el equipo en reposo. v0.5 añade un **modo reposo**: cuando ninguna otra app suena por la salida, un tono breve se repite cada 2 minutos y llega a su nivel aunque el volumen de Windows sea bajo.

<p align="center">
  <img src="assets/banner.svg" alt="KRK Wakeup: una señal breve, tus parlantes listos" width="100%">
</p>

## Interfaz

<p align="center">
  <img src="assets/ui-compact.png" alt="Ventana compacta de KRK Wakeup" width="420">
</p>

<details>
<summary>Ver ajustes de señal</summary>

<p align="center">
  <img src="assets/ui-expanded.png" alt="Ventana ampliada con ajustes de señal" width="420">
</p>

</details>

Las capturas muestran la interfaz real en Windows sin una salida de audio seleccionada. La nitidez en escala 4K depende del escalado DPI de Windows; todavía falta revisarla en un monitor 4K físico.

## Señal en reposo

Las versiones anteriores enviaban un pulso de 1 s cada pocos minutos y cerraban el stream. La revisión de v0.4.0 encontró tres debilidades en esa señal, no en el temporizador:

- **El DAC se dormía entre pulsos.** Sin ningún stream abierto, Windows deja de alimentar al SMSL SU-1; al llegar el pulso, el DAC todavía está despertando y puede comerse el inicio, o todo. Pasa justo cuando no suena nada más por el DAC: con audífonos o con la pantalla apagada.
- **El nivel dependía del volumen de Windows.** El 1 % se aplica antes del volumen: con Windows al 20 % el pulso salía unos 24 dB más débil que al 100 %.
- **Un sonido breve aplazaba el pulso.** Una notificación de Windows contaba como «audio útil» y posponía el pulso un intervalo completo.

Qué hace ahora:

- **Tono en reposo (v0.5.1).** Con la app activa mantiene abierto un stream hacia la salida guardada para que el DAC no quede inactivo. Tras **2 minutos sin audio de otras apps** suena un tono de **20 Hz al 2 % durante 20 segundos, cada 2 minutos**, con entrada y salida suaves. Está muy por debajo de los 65 Hz desde los que rinden los GoAux 3, así que no debería oírse. Cuando suena otra app el tono se calla enseguida; si una notificación lo interrumpe, vuelve a empezar unos 5 segundos después. Se ajusta en **Más ajustes**: activar o no, frecuencia y nivel. Con nivel 0 el stream queda abierto sin tono.
- **Arranque y cierre suaves (v0.4.1).** Al abrir el stream, el tono espera 2 s en silencio y después sube de a poco; al pausar o salir se apaga en 0,3 s. En v0.4.0 el tono entraba mientras el DAC todavía se abría y se cortaba en 5 ms al cerrar, lo que podía oírse como un golpe.
- **Pulsos con espera.** Todo pulso va precedido de 1,5 s inaudibles para que el DAC despierte antes del tono, también con la señal en reposo activa: un stream abierto puede estar llevando silencio.
- **Compensación de volumen.** El nivel digital sube para contrarrestar el volumen de Windows y el de la app en el mezclador, como máximo 30 veces y sin pasar del 50 % digital; alcanza para volúmenes de Windows desde un 15 %, aproximadamente. Por debajo, la ventana avisa «Pulso débil: sube el volumen». Al subir el volumen, el nivel baja en una fracción de segundo. Se desactiva con `CompensateVolume=0` en `settings.ini`. **Probar tono** no se compensa, y los pulsos que salen mientras suena otra app tampoco.
- **Sin aplazamientos.** Ningún sonido cancela un pulso. Solo el audio sostenido de otra app, medido después del volumen y al menos tan fuerte como el pulso, permite usar el intervalo configurado en lugar de los 5 minutos.
- **Sin atenuación por llamadas.** La app pide a Windows que no le baje el volumen cuando hay una llamada en curso.

La ventana muestra el estado aplicado en la segunda línea: «Señal en reposo: tono de 20 Hz al 2 %», «próximo tono en 01:15», «sin tono, hay audio sonando», o por qué no está activa (salida no disponible, en uso exclusivo, silenciada en Windows). Si aparece «Señal débil: sube el volumen de Windows», el volumen es tan bajo que la compensación llegó a su tope.

Dos cosas a saber. Windows trata un stream abierto como motivo para **no suspender el equipo por inactividad**; apagar la pantalla no se ve afectado. Y si los parlantes se apagan igual, pulsa **Se apagaron** para guardar el registro y sube el nivel del tono (3–4 %) y después su frecuencia (30–40 Hz), de uno en uno.

## Intervalo y modo de protección

- **Otra app sonando por el DAC, con pantalla encendida, sesión desbloqueada y el DAC como salida predeterminada:** se usa **Intervalo con audio**.
- **Nadie suena por el DAC desde hace 2 minutos, audífonos u otra salida predeterminada, sesión bloqueada, pantalla apagada o atenuada:** se usa el menor entre ese intervalo y **5 minutos**.
- **Pantalla, salida predeterminada o audio de otras apps desconocidos/sin datos recientes:** también se aplican los 5 minutos. Un intervalo menor se conserva.

La ruta predeterminada se consulta aproximadamente cada segundo con [GetDefaultAudioEndpoint](https://learn.microsoft.com/en-us/windows/win32/api/mmdeviceapi/nf-mmdeviceapi-immdeviceenumerator-getdefaultaudioendpoint), para los roles de consola y multimedia. Si cualquiera utiliza otra salida, se activa la protección. Esto solo cambia la temporización: **el destino de los pulsos sigue siendo el SMSL guardado**. El planificador consulta el estado por su cuenta, sin depender del temporizador de la ventana.

Al entrar o salir de protección se recalcula el plazo desde el último pulso, sin empezar una espera completa nueva. Con un pulso ya vencido se envía al volver a evaluar. La ventana muestra **pulso cada 05:00** (o tu intervalo menor). Los errores de audio conservan el reintento cada 5 segundos.

El audio de otras apps se mide por sesión de Windows, sin contar la señal de esta app, y después del volumen: una notificación o un video casi en silencio no reemplazan la señal. Si la lectura falla o se detiene, la señal vuelve sola. **Probar tono** y **Probar pulso** siguen disponibles con la utilidad pausada. Los cambios de pantalla usan [notificaciones de la sesión de Windows](https://learn.microsoft.com/en-us/windows/win32/power/power-setting-guids); el bloqueo activa protección aunque no llegue una notificación de pantalla.

La utilidad busca **prevenir** el reposo; no se considera capaz de volver a encender unos KRK que ya se apagaron.

## Por qué existe

Los GoAux pueden entrar en reposo cuando llevan un tiempo sin recibir señal. En el equipo de prueba, el reposo se estimó inicialmente en **unos 15 minutos**; el fallo con un intervalo de 20 minutos confirma que ese intervalo no deja margen suficiente, pero no establece el tiempo exacto de reposo. El [manual oficial de KRK](https://cdn.shopify.com/s/files/1/0566/0809/6342/files/KRK-GoAux-Monitor-System-Product-User-Manual.pdf?v=1705178896) explica cómo controlar el reposo manualmente, pero no especifica el intervalo de reposo automático ni el nivel mínimo de señal que lo reinicia. Por eso ambos parámetros se validan en el equipo real.

La idea es sencilla: mientras nadie más les mande audio, la utilidad mantiene una señal discreta para que los parlantes no se duerman.

## Qué ofrece

- Icono junto al reloj de Windows y una ventana compacta con tema negro OLED. Las pruebas de audio, las acciones principales y los ajustes avanzados están separados en grupos. La interfaz ajusta fuentes y controles al DPI de cada monitor para verse nítida en pantallas de alta resolución; falta validarla visualmente en un monitor 4K real.
- Salida de audio fija: cambiar la salida predeterminada a auriculares Bluetooth no cambia el destino del pulso.
- Prueba de tono audible de 3 segundos (440 Hz, 5 % de nivel digital), prueba del pulso configurado, pausa, intervalo con audio configurable y un máximo de 5 minutos en reposo, con audífonos, bloqueo o pantalla apagada/atenuada.
- Ajustes ampliables de reposo estimado, duración, frecuencia y nivel digital de la señal.
- Inicio opcional al entrar en la cuenta de Windows, sin instalador ni privilegios de administrador.
- Reintentos cada 5 segundos ante fallos de audio y recuperación inmediata al reanudar Windows; nunca redirige los pulsos automáticamente a otra salida.
- Diagnóstico detallado **optativo y desactivado inicialmente**, con un reporte por ejecución y registro de errores, pantalla, bloqueo y suspensión.
- Botón **Se apagaron**: guarda lo que pasó hasta ese momento, aunque el diagnóstico esté desactivado.
- Contador del último audio de otras aplicaciones en la salida seleccionada, sin contar la señal propia.
- Recuperación de envíos bloqueados mediante un proceso de audio con tiempo límite; pausar, salir o cambiar de salida cancela el envío activo.

El alcance inicial es **Windows 11 x64 → USB → SMSL SU-1 → RCA → KRK GoAux 3**. Windows 10 queda como objetivo de compatibilidad posterior, sujeto a pruebas.

## Descargar y probar

1. En [Releases](https://github.com/reiterstahl/krk-wakeup/releases), descarga **`krk-wakeup-v0.4.2-windows-x64.zip`** de la versión **v0.4.2** y extrae su contenido en una carpeta estable. Incluye `krk-wakeup.exe`, la licencia y la documentación. v0.5.1 todavía no está publicada: se descarga como `krk-wakeup-windows-x64` desde la última ejecución de [Windows build](https://github.com/reiterstahl/krk-wakeup/actions/workflows/windows.yml).
2. Si ya ejecutas una versión anterior, usa **Salir** en su icono junto al reloj antes de reemplazar el archivo `.exe`. La configuración se conserva. Ejecuta la versión nueva manualmente una vez: si ya tenías activado el inicio con Windows, actualizará la ruta registrada para el nuevo ejecutable.
3. Abre la aplicación y selecciona la salida de reproducción que corresponde al **SMSL SU-1**. Puedes comparar su nombre con **Configuración → Sistema → Sonido** de Windows.
4. Con un volumen cómodo en los GoAux, pulsa **Probar tono**. Reproduce 3 segundos a 440 Hz y 5 % de nivel digital solo por la salida seleccionada, incluso si la aplicación está pausada. Confirma que se oye en los GoAux y no en otro dispositivo. Después, pulsa **Probar pulso**: usa la señal automática configurada, cuyo perfil inicial es **80 Hz**, **3000 ms** y **1 %** de nivel digital, con **Intervalo con audio** de 15:00 y **Reposo estimado** de 25:00. Ajusta estos valores en **Más ajustes** si la señal molesta o no evita el reposo.
5. Guarda la configuración. Cambia la salida predeterminada de Windows a tus auriculares BT y comprueba que la prueba sigue saliendo solo por el DAC. Después, deja los GoAux sin otro audio durante más de su tiempo habitual de reposo y observa si permanecen activos.

Los campos de tiempo usan `mm:ss`. **Reposo estimado** sirve de referencia para calibrar; no modifica el temporizador interno de los KRK. **Intervalo con audio** se aplica mientras otra app suena por el DAC; en reposo son 5 minutos como máximo. Si el intervalo iguala o supera el reposo estimado, la app muestra un aviso.

**Frecuencia** acepta de **10 a 15000 Hz**. Para ensayar una frecuencia baja, usa **Probar pulso**, que reproduce tus ajustes. **Probar tono** sigue siendo la prueba audible fija de 440 Hz. Las frecuencias bajas son experimentales: su eficacia para evitar el reposo aún debe comprobarse en los GoAux.

Un intervalo de **20 minutos** no evitó el reposo en los GoAux de prueba; **18 minutos** funcionó inicialmente, pero después se observaron apagados intermitentes con 18 y 15 minutos, con pantalla apagada y el PC despierto. Un único pulso perdido con ese intervalo puede dejar unos 36 minutos sin señal efectiva. v0.3.0 añadió cinco minutos con pantalla apagada, pero se reportó otro apagado al usar audífonos. v0.3.1 amplía la protección a otra salida predeterminada, bloqueo y pantalla atenuada, y evita aplazamientos por el medidor dentro de ese modo. Si se apagan incluso con un intervalo corto, usa **Probar tono** para confirmar la ruta de audio y ajusta nivel y duración de uno en uno. El umbral de detección de los GoAux no está publicado en su manual. Comprueba también que Windows y el SMSL SU-1 no estén silenciados.

**Al bloquear Windows con Win + L**, la utilidad sigue ejecutándose mientras el equipo permanezca encendido. Si Windows entra en suspensión o hibernación, los procesos de escritorio se pausan y la app solicita un nuevo pulso al reanudar, siempre que esté activa y tenga una salida seleccionada. [Documentación de Microsoft sobre suspensión](https://learn.microsoft.com/en-us/windows-hardware/design/device-experiences/integrating-apps-with-modern-standby).

## Diagnóstico optativo y última actividad

Haz clic derecho en el icono junto al reloj y elige **Activar diagnóstico**. La opción se guarda inmediatamente y se conserva al reiniciar la app. **Desactivar diagnóstico** detiene las escrituras. Inicialmente está apagado, incluso al actualizar desde v0.1.3. El contador de actividad de la ventana sigue funcionando en memoria aunque no guardes registros.

**Abrir registros** abre `%LOCALAPPDATA%\KRKWakeup\Logs`. Cada ejecución tiene un archivo `krk-wakeup-<UTC>-<PID>.log`, con identificador de instancia, versión, parámetros de señal y tiempos UTC. Los archivos rotan aproximadamente a 1 MiB y se conservan hasta 12 partes/reportes. Los registros antiguos de v0.1.3 permanecen en su ubicación anterior.

| Dato del reporte | Qué permite comprobar |
| --- | --- |
| `pulse_start`, `pulse_ok`, `pulse_error` | Cada intento, su retraso, resultado, duración y etapa/código de error. |
| `last_pulse_utc`, `last_pulse_age_ms` | Último pulso confirmado por Windows en la salida actual y tiempo transcurrido. |
| `last_audio_utc`, `last_audio_age_ms` | Última señal observada en esa salida, incluida música y audio de otras aplicaciones. |
| `poll_age_ms`, `progress_age_ms`, `attempt_age_ms` | Si el observador seguía respondiendo, estaba reconectando o dejó de obtener lecturas. |
| `display_state`, `session_lock`, `power_suspend`, `power_resume` | Pantalla apagada/encendida, bloqueo y suspensión/reanudación real. |
| `screen_policy`, `lock_policy`, `output_policy`, `protection`, `effective_interval_s` | Cambios de pantalla, bloqueo y ruta; protección e intervalo efectivo. |
| `default_output_known`, `selected_is_default` | Si la ruta predeterminada pudo consultarse y coincide con la salida guardada. No se guardan identificadores. |
| `resting`, `program_peak_pct`, `program_audible_age_ms`, `program_useful_age_ms` | Si los parlantes están en reposo, y nivel y antigüedad del audio de otras apps después del volumen de Windows. |
| `keepalive_state`, `keepalive_tone`, `keepalive_played_ms`, `keepalive_digital_level_pct`, `keepalive_path_gain`, `keepalive_underruns` | Estado de la señal en reposo, si el tono está sonando, audio que Windows consumió, nivel digital tras compensar, ganancia del volumen de Windows y cortes. `weak=1` en `pulse_ok` indica un pulso por debajo del nivel pedido. |
| `heartbeat` | Resumen cada 30 segundos con la actividad, pantalla, intervalo efectivo y estado del trabajador. |

La ventana muestra **Audio de otras apps hace mm:ss** y cada cuánto sale un pulso en ese momento. Se consultan los medidores cada 100 ms, sin grabar audio. El historial comienza al abrir la app y se reinicia si eliges otra salida.

**Si los parlantes se apagan**, pulsa **Se apagaron** en la ventana, o en el menú del icono, en cuanto lo notes. La app recuerda en memoria aproximadamente el último día de eventos, y ese botón los guarda en `krk-apagado-<fecha>-<hora>.log` y abre la carpeta. Se pierden al cerrar la app o apagar el equipo.

Hay límites: el [medidor de Windows](https://learn.microsoft.com/en-us/windows/win32/api/endpointvolume/nn-endpointvolume-iaudiometerinformation) mide antes del volumen/mute del endpoint, y un medidor por software no ve audio en modo exclusivo. Además, cada [lectura cubre un período del dispositivo](https://learn.microsoft.com/en-us/windows/win32/api/endpointvolume/nf-endpointvolume-iaudiometerinformation-getpeakvalue), por lo que el muestreo puede perder sonidos muy breves. Un dato desconocido o un observador sin respuesta no se presentan como silencio confirmado. `pulse_ok` tampoco demuestra sonido físico por RCA ni que los KRK reiniciaran su temporizador.

El informe solo guarda tiempos, estados y niveles/metadatos; no graba audio ni incluye nombres del equipo, rutas del ejecutable o identificadores de dispositivos. Para probar esta versión, conserva tu intervalo y activa el diagnóstico: el reporte mostrará `protection=1` y `effective_interval_s=300` al usar audífonos o bloquear Windows (o tu intervalo menor). Enciende manualmente los KRK si ya están en reposo antes de comenzar. Si los parlantes se apagan, conserva el reporte de esa ejecución y anota la hora aproximada.

## Revisión de fiabilidad

Un envío ahora se ejecuta en una copia oculta y acotada del mismo ejecutable. Si el controlador se bloquea, vence un límite global de duración del pulso más 10 segundos; el helper se termina y la app reintenta. Se mantienen la precarga del búfer, la comprobación de vaciado y el intervalo entre comienzos de pulso. También se borran los datos del último pulso al cambiar de salida y se cancelan envíos antiguos al pausar, salir o cambiar la señal.

La [revisión de v0.5](docs/REVIEW-2026-12-27.md) explica el modo reposo y por qué fallaba v0.4.2. La [revisión de v0.4.0](docs/REVIEW-2026-11-14.md) explica la señal continua y cómo se verificó. La [revisión de v0.3.1](docs/REVIEW-2026-11-03.md) detalla la corrección de audífonos y sus pruebas; la [revisión anterior](docs/REVIEW-2026-10-18.md) cubre el aislamiento de audio y diagnóstico. La prueba de una llamada que nunca vuelve usa un renderer simulado; no sustituye las pruebas reales del SMSL SU-1 con la pantalla apagada.

## Inicio con Windows

El ejecutable es portable. Extráelo primero a una carpeta donde vaya a permanecer. En la app, abre **Más ajustes**, cambia **Iniciar con Windows** a **Sí** y pulsa **Guardar**. La app guarda la ruta completa del `.exe` en la [clave `Run` de tu usuario](https://learn.microsoft.com/en-us/windows/win32/setupapi/run-and-runonce-registry-keys); Windows lo iniciará al entrar en esa cuenta. No hace falta instalarlo. Desde v0.4.2 la opción viene **activada**: la primera vez que abras la app queda registrada con la ruta desde donde la abriste, así que extráela antes a su carpeta definitiva; si no la quieres, cámbiala a **No** y pulsa **Guardar**. Desde v0.1.2, abrir la app repara una entrada ausente o con ruta anterior si la opción estaba activada; **Guardar** también actualiza siempre el registro. La reparación se prueba automáticamente en Windows, aunque todavía falta comprobar un nuevo inicio de sesión real con la versión actual.

Si mueves o renombras el ejecutable, abre la app desde su nueva ubicación para que repare la ruta; también puedes pulsar **Guardar**. Al entrar en Windows, la app puede iniciar oculta en el área de notificación: revisa los iconos ocultos junto al reloj. Si no aparece, comprueba que **KRK Wakeup** esté activado en **Configuración → Aplicaciones → Inicio** de Windows y que el `.exe` permanezca en su carpeta. Puedes desactivar el inicio desde la app. Los ajustes se guardan aparte en `%LOCALAPPDATA%\KRKWakeup\settings.ini`.

## Cómo funciona

La aplicación usa la [API de dispositivos de audio de Windows](https://learn.microsoft.com/en-us/windows/win32/coreaudio/getting-the-default-device-endpoint-for-stream-routing) para guardar el identificador de la salida seleccionada y abrirla directamente. El generador envía una onda breve con entrada y salida suaves mediante [WASAPI en modo compartido](https://learn.microsoft.com/en-us/windows/win32/coreaudio/wasapi). El audio normal y los auriculares BT pueden convivir con la utilidad.

En esta conexión analógica Windows identifica el **SMSL SU-1**, no los parlantes conectados al otro extremo de los RCA. Puede detectar si desaparece el DAC USB, pero no si se retira solo el cable RCA o se apagan los GoAux. Tampoco puede confirmar por software que un pulso haya reiniciado el temporizador interno de los parlantes: eso se comprueba observándolos.

La ventana y el icono usan Win32, con manifiesto Per-Monitor V2 y escalado DPI de fuentes, controles y dibujo; el audio, WASAPI; la compilación, CMake y MSVC. El ejecutable enlaza el runtime de C++ estáticamente. La aplicación no requiere privilegios de administrador ni modifica el firmware de los parlantes.

## Compilar

Instala Visual Studio 2022 con **Desktop development with C++** y CMake. En PowerShell:

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release
```

El archivo estará en `build\Release\krk-wakeup.exe`. Cada cambio en `main` ejecuta la compilación y pruebas de arranque, registro de inicio, vaciado/temporización, política de protección y aplazamiento por audio, planificador real con cambios simulados de salida y destino fijo, aislamiento de llamadas bloqueadas, diagnóstico optativo y recuperación con eventos de bloqueo y reanudación simulados en GitHub Actions. Estas pruebas no miden el reposo físico; los [pasos de validación](docs/PLAN.md) describen esa comprobación.

## Proyecto

KRK Wakeup es software libre bajo la [licencia MIT](LICENSE), con copyright de **reiterstahl**. Permite usar, modificar y redistribuir el software, incluso comercialmente, conservando el aviso de copyright y la licencia. El software se proporciona sin garantías.

KRK Wakeup es un proyecto independiente y no está afiliado a KRK, Gibson ni SMSL.
