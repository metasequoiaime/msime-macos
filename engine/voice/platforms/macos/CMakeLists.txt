# Manual macOS probe: records from the default input device through the shared miniaudio
# capture adapter and writes a 16 kHz mono WAV. Never registered with CTest: automated tests
# must not open a microphone (see engine/voice/AGENTS.md).
add_executable(msime_voice_record_probe record_probe.cpp)
target_link_libraries(msime_voice_record_probe PRIVATE MetasequoiaIme::VoiceCapture MetasequoiaIme::Voice)
