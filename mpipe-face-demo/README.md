# Zephyr mpipe face pixelation demo

The shared [application](app/README.md) uses ExecuTorch and Ethos-U85 to
detect faces and combine the resulting boxes with the source frames in mpipe.

| Platform | Build entry point |
| --- | --- |
| Alif Ensemble E8 APSS | `sh platforms/alif-e8-apss/build.sh` |
| Alif Ensemble E8 RTSS-HP | `sh platforms/alif-e8-rtss-hp/build.sh` |

Run these entry points from the demo directory after following the
[pinned workspace setup](app/docs/setup.md). The Alif builds select the
existing runtime LCD, USB camera and SDS modes. See the [app guide](app/README.md)
for the fixed-mode builds, model export and hardware instructions.
