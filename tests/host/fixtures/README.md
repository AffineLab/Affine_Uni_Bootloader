# STM32F072 Lite R1 guard fixtures

The three HEX fixtures contain the first `0x204` bytes of stamped Lite R1
loader BINs built from `v0.2.0-rc.1` with Arm GNU 13.3.Rel1, for USB, UART
and dual transport. `_guard_end` is `0x08000204` in all three. The host test
uses these bytes with synthetic bodies to exercise the migration planner.
