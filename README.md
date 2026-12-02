# latido

Salvapantallas ASCII para Wayland (layer-shell + GLES3): corazón anatómico que late en un monitor
y ondas que se expanden, sincronizadas, por todos los monitores. Sin contraseña: tecla o clic y se quita.

    make && make install        # ~/.local/bin/latido
    latido --heart DP-2 [--fps 60] [--bpm 66] [--speed 650] [--font-size 12] [--font PATRÓN|RUTA]

Ligero: la escena se calcula por celda de carácter (pasada 1, textura pequeña) y la pasada 2 solo
copia glifos. ~0,6 % de un núcleo de CPU. Pixel shift lento y deriva del corazón para la OLED.

## Salto automático

`latido --daemon` (arranca con Hyprland) salta tras `minutos` sin actividad. No salta con música o
vídeo sonando (MPRIS + inhibidores de inactividad), con un juego abierto (Steam o la lista `juegos`),
con una ventana a pantalla completa ni mientras se usa un mando; un botón del mando lo quita.

## Ajustes

`~/.config/latido/latido.conf` (se crea solo, en castellano y comentado). Los cambios valen para el
próximo salto; el tiempo de espera, al momento. `LATIDO_DEBUG=1 latido --daemon` explica qué hace.

## Contraseña

`pedir_contrasena = true` en latido.conf (o `latido --lock`): bloqueo de sesión real (ext-session-lock).
La primera tecla rasga el corazón y ya cuenta como parte de la contraseña; se comprueba con cada tecla
(unix_chkpwd, ~15 ms, en un hilo) y entra en cuanto es correcta. Escape borra; Enter con una incorrecta
sacude el campo. Para probar sin riesgo: `latido --lock --timeout 60` (se desbloquea solo al minuto).
