# latido

Salvapantallas ASCII para Wayland (layer-shell + GLES3): corazón anatómico que late en un monitor
y ondas que se expanden, sincronizadas, por todos los monitores. Sin contraseña: tecla o clic y se quita.

    make && make install        # ~/.local/bin/latido
    latido --heart DP-2 [--fps 60] [--bpm 66] [--speed 650] [--font-size 12] [--font PATRÓN|RUTA]

Ligero: la escena se calcula por celda de carácter (pasada 1, textura pequeña) y la pasada 2 solo
copia glifos. ~0,6 % de un núcleo de CPU. Pixel shift lento y deriva del corazón para la OLED.
