# camera_flash_stress

Device test for [issue #83](https://github.com/joshuawowk/sentinel-components/issues/83): a silent watchdog reset
(reset reason 7) of an ESP32-P4 (M5Stack Tab5) when flash is written while the camera streams. Not an app for people.
Everything runs from the console; `main/main.c` lists the commands.

The reset needs three things at once: the camera streaming, a flash operation, and other work that pushes the frame
interrupt's flash and PSRAM data out of the L1 cache (`run mem` or `run view`). Without the third, the test ran for
minutes with no reset.

    fix 0 1             the repair of tab5_camera off
    cam on
    run mem 0 0 1       PSRAM copies on both cores
    run mem 1 0 1
    run nvs 0 1000 40   1000 settings writes on core 0, one every 40 ms

It resets within seconds. After the next start `last` says where the interrupt was. With `fix 1 1` (the default) the
same load runs to its end, and `stat` counts the frames handled `late`.

`cycle 20` opens and closes the camera 20 times and prints the free memory and the number of tasks each time. Until v0.42.0 every
closing left a task behind.

Each `nvs`, `cfg`, `hold`, `erase` and `full` operation wears the app's own NVS area. Keep the counts low.
