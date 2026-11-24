idf_component_register(
    SRCS
        "main.c"
        # portable logic, tested on a PC (shared/test/run.sh)
        "core/devices.c" "core/app.c" "core/gps.c" "core/settings.c" "core/log_format.c"
        # hardware
        "hw/storage.c" "hw/can_bus.c" "hw/gps_port.c" "hw/inputs.c" "hw/light_sensor.c"
        "log/logger.c"
        "audio/alarm.c"
        "net/offload.c"
        "ui/ui.c" "ui/dash.c" "ui/pages.c" "ui/menu.c"
    INCLUDE_DIRS
        "." "core" "hw" "log" "audio" "net" "ui"
        "../../shared"          # canonical bus.h
    REQUIRES
        driver
        esp_adc
        esp_app_format
        esp_timer
        fatfs
        nvs_flash
)
