/*
 * Signal Request Table — WPL10 AC Heat Pump
 *
 * IMPORTANT — bus and bitrate:
 *   On the WPL 10 AC + WPM3 the full data set (DHW/boiler temperature, setpoints)
 *   is only available on the WPM3's CAN B / display connection at 50 kBit/s. On
 *   CAN A (20 kBit/s) the Boiler does not answer read requests. Set can_bit_rate
 *   to 50kbps and tap the CAN B / display connector.
 *
 * NOTE — sender:
 *   The Boiler (0x180) originally only answered DHW/setpoint reads sent as
 *   FES_COMFORT (0x100), but impersonating the WPM3 display destabilised the bus
 *   (bus-off after prolonged operation). The 0x100 sender override was removed and
 *   all reads use the normal ComfortSoft sender (0x680), which the Boiler answers
 *   on the CAN B / display connection.
 *
 * Member layout (verified via capture on CAN B / display):
 *   - KESSEL (0x180):  outside temp, DHW actual/setpoint, room setpoints
 *   - KESSEL_CANB (0x201, the WPM3 display): DHW Einstell setpoints (0x0013/0x0a06)
 *   - MANAGER (0x480): clock, operating mode, EVU lock
 *   - HEIZMODUL (0x500): compressor/defrost state, energy counters
 *   - RAUMFERNFUEHLER_2 (0x401): room actual temperature (0x4ec7), humidity (0x4ec8)
 *
 * See signal_requests_base.h for the base macro definition.
 */

#ifndef SIGNAL_REQUESTS_WPL10AC_H
#define SIGNAL_REQUESTS_WPL10AC_H

#include "config.h"
#include "signal_requests_base.h"

extern const SignalRequest signalRequests[] = {
    SIGNAL_REQUESTS_BASE  // date/time, EVU lock, operating mode, energy counters
    {"WW_ECO",                              FREQ_1MIN,  cm_manager    }, // DHW eco mode (was a YAML poller, #98)

    // ========================================================================
    // BOILER / KESSEL (0x180)
    // ========================================================================
    {"AUSSENTEMP",                          FREQ_30S,   cm_kessel     },
    {"RUECKLAUFISTTEMP",                    FREQ_30S,   cm_kessel     },
    {"HILFSKESSELSOLL",                     FREQ_30S,   cm_kessel     },
    {"KESSELSOLLTEMP",                      FREQ_30S,   cm_kessel     },
    {"SPEICHERISTTEMP",                     FREQ_30S,   cm_kessel     }, // DHW actual temperature
    {"SPEICHERSOLLTEMP",                    FREQ_10MIN, cm_kessel     },
    {"EINSTELL_SPEICHERSOLLTEMP",           FREQ_10MIN, cm_kessel_canb},
    {"EINSTELL_SPEICHERSOLLTEMP2",          FREQ_10MIN, cm_kessel_canb},

    // ========================================================================
    // HEATING MODULE (0x500) — compressor/defrost state, verified
    // ========================================================================
    // Fault code of the heat pump module (IWS), decoded via ErrorList (0 = "Keine Stoerung").
    // Raw reads 2026-12-08: 0x500 answers the real code (0x0000, no fault); MANAGER, KESSEL
    // and KESSEL_CANB answer the placeholder 0x00fa on this index, so it is requested here only.
    {"FEHLERMELDUNG",                       FREQ_1MIN,  cm_heizmodul  },
    {"VERDAMPFERTEMP",                      FREQ_30S,   cm_heizmodul  },
    {"WPVORLAUFIST",                        FREQ_30S,   cm_heizmodul  }, // flow temperature, Delta T input
    // Return temperature from the same member: deltaTInputs() only pairs sensors of one
    // measuring circuit (HEIZMODUL = IWS B1/B2). Scan 2026-12-08: 0x0016 answers 25.4 °C.
    // KESSEL RUECKLAUFISTTEMP below stays for its entity/fallback; main's old Delta T mixed
    // the IWS flow with that Kessel sensor, which is why it looked alive there.
    {"RUECKLAUFISTTEMP",                    FREQ_30S,   cm_heizmodul  },
    // ABTAUUNGAKTIV (0x0061) is not requested: it carries 0x0200 while the compressor runs
    // (raw read 2026-12-08, same finding as on the WPL13E). That is no bool, so it decodes to
    // "?" and updateSensor() drops it - the entity could only ever show a frozen "off".
    // The defrost is reported by calculated abtauung_laeuft (ZEITDAUER_LETZTE_ABTAUUNG).
    {"STARTS_ABTAUUNG",                     FREQ_30MIN, cm_heizmodul  },
    // 0 while a defrost runs (calculated abtauung_laeuft), the same source the WPL13E uses.
    // Both registers answer on 0x500 (280 s / 5494 on 2026-12-08); that the duration drops to
    // 0 during a defrost is still to be observed on a WPM3.
    {"ZEITDAUER_LETZTE_ABTAUUNG",           FREQ_1MIN,  cm_heizmodul  },

    // ========================================================================
    // ROOM SETPOINTS — single member (MANAGER) to avoid duplicate/-255 entities
    // ========================================================================
    {"RAUMSOLLTEMP_I",                      FREQ_30S,   cm_manager    },
    {"RAUMSOLLTEMP_NACHT",                  FREQ_30S,   cm_manager    },

    // ========================================================================
    // DEFROST DIAGNOSTICS — read-only, semantics unverified on WPL 10 AC
    // ========================================================================
    // No write path and no button: ABTAUEN_EINLEITEN (0x4f2d) stays untouched because its
    // write value is unknown. Only these three answer on HEIZMODUL 0x500 (scan 2026-12-08);
    // ABTAU_FROSTSCHUTZ answered 0x8000 there and the other defrost registers of the table
    // did not answer on any member, so they stay out. 1/min because a defrost lasts ~3.6 min.
    {"ELEKTRONISCHE_ABTAUBEDARFSERKENNUNG", FREQ_1MIN,  cm_heizmodul  },
    {"ELEKTRONISCHE_ABTAUENDEERKENNUNG",    FREQ_1MIN,  cm_heizmodul  },
    {"TEMPERATURDIFFERENZ_ABTAUAUSLOESUNG", FREQ_1MIN,  cm_heizmodul  },

    // ========================================================================
    // ENERGY COUNTERS (HEIZMODUL 0x500) — verified
    // ========================================================================
    SIGNAL_REQUESTS_ENERGY_IWS  // daily and total energy counters (signal_requests_base.h)
};

extern const size_t SIGNAL_REQUEST_COUNT_VALUE = sizeof(signalRequests) / sizeof(SignalRequest);

#endif // SIGNAL_REQUESTS_WPL10AC_H