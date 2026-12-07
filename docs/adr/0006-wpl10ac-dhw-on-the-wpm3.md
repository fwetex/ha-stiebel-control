# ADR-0006: WPL 10 AC DHW setpoints live on the WPM3 (CAN-B)

- **Status:** Accepted
- **Date:** 2026-12-07

## Context

On the WPL 10 AC the WPM3 display node (0x201, `KESSEL_CANB` in `CanMembers[]`) owns the two
DHW Einstell registers 0x0013 (`EINSTELL_SPEICHERSOLLTEMP`) and 0x0a06
(`EINSTELL_SPEICHERSOLLTEMP2`). The manager does not apply writes to them; this was verified on
the unit while working on the WPL 10 AC model support. The active DHW setpoint may follow the ECO
register (0x0a06) even in comfort mode, so writing only 0x0013 can leave the setpoint unchanged.
The generic profile routed the setpoint to the manager and wrote a single register.

## Decision

- `kProfileWpl10ac` enables `canBDhwRoutes` (read, write and state on `KESSEL_CANB`) and
  `syncDhwSetpoints`.
- A DHW setpoint change writes both 0x0013 and 0x0a06 with the same value, on both the MQTT set
  command path and the paced SG Ready writes.
- The ECO register is not a separate writable entity on this model; it is kept in sync. Its raw
  sensor stays.
- The EVU lock writes the WPM3 standby label `Bereitschaftsbetrieb`. The WPM3 refuses the WPM2
  label `Bereitschaft` in `TranslateString()`.
- The WPL 10 AC request table polls both registers on `KESSEL_CANB`.

The WPL 10 AC has one heating circuit, so the profile sets `singleHeatingCircuit`.

## Consequences

The WPL 10 AC DHW entities move from `MANAGER` to `KESSEL_CANB`; Home Assistant creates new entity
IDs for them. A setpoint change costs two writes and two read-backs instead of one of each. Other
models keep their routes because the new flags are false in their profiles.
