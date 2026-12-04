# The Tab5's BMI270 motion sensor (see include/tab5_imu.h). Bosch's Sensor API is vendored in
# bosch/ (BSD-3-Clause, bosch/PROVENANCE.md): only bmi2.c and bmi270.c are built.
idf_component_register(SRCS "tab5_imu.c" "bosch/bmi2.c" "bosch/bmi270.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "bosch"
                       PRIV_REQUIRES tab5_board esp_driver_i2c esp_timer)
# Bosch's code is not clean under the apps' warnings; its warnings are not errors here.
set_source_files_properties("bosch/bmi2.c" "bosch/bmi270.c" PROPERTIES COMPILE_OPTIONS "-Wno-error;-Wno-unused-parameter")
