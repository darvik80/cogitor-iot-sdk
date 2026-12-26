idf_component_register(
    SRCS
        "../../../../src/motor/pid.cpp"
        "../../../../src/motor/velocity_ramp.cpp"
        "../../../../src/motor/dc_motor.cpp"
        "../../../../src/motor/stepper_motor.cpp"
        "../../../../src/motor/servo_motor.cpp"
    INCLUDE_DIRS "../../../../include"
    REQUIRES cogitor-core
)
target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_20)
target_compile_options(${COMPONENT_LIB} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>
    $<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics>)
