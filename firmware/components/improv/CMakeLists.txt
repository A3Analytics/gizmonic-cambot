# Improv Wi-Fi setup. improv.c is plain C and host tested; improv_serial.c
# runs it on the USB serial port.
idf_component_register(
    SRCS "improv.c" "improv_serial.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_uart
)
