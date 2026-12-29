idf_component_register(
    SRCS
        src/pid.cpp
        src/velocity_ramp.cpp
        src/dc_motor.cpp
        src/stepper_motor.cpp
        src/servo_motor.cpp
    REQUIRES cogitor-core
)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>)
