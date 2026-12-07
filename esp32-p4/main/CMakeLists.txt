idf_component_register(SRCS "main.cpp"
                    PRIV_REQUIRES esp_wifi esp_video esp_timer esp_system esp_driver_tsens lwip freertos gen_bmgr_codes
                    INCLUDE_DIRS ".")
