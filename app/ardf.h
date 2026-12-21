/* Copyright 2023 Dennis Real
 * https://github.com/reald
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 *     Unless required by applicable law or agreed to in writing, software
 *     distributed under the License is distributed on an "AS IS" BASIS,
 *     WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *     See the License for the specific language governing permissions and
 *     limitations under the License.
 */

#ifndef APP_ARDF_H
#define APP_ARDF_H

#ifdef ENABLE_ARDF

#include "driver/keyboard.h"

#define LIMIT_TO_RANGE(x, low, high) ( ((x) > (high)) ? (high) : (((x) < (low)) ? (low) : (x)) )


#define ARDF_NUM_FOX_MAX 10
#define ARDF_GAIN_INDEX_DEFAULT 7
#define ARDF_GAIN_INDEX_DF_SIMPLE 5
#define ARDF_GAIN_INDEX_MIDDLE 4
#define ARDF_CYCLE_END_BEEP_S_MAX 30
#define ARDF_FOX_DURATION_MIN 100 // *10ms
#define ARDF_FOX_DURATION_MAX 99999 // *10ms

#define ARDF_MEM_MODE_FREQ_TOGGLE_S 3 // in frequency mode: toggle memory number and frequency every 3 s

#define ARDF_DEFAULT_CYCLE_END_BEEP_S 12 // warn with beep 12s before end of fox cycle
#define ARDF_DEFAULT_DF_SIMPLE false
#define ARDF_DEFAULT_ENABLE true
#define ARDF_DEFAULT_FOX_DURATION 6000 // *10ms
#define ARDF_DEFAULT_GAIN_REMEMBER 1
#define ARDF_DEFAULT_NUM_FOXES 5
#define ARDF_DEFAULT_RSSI0AT100M 115

#define ARDF_RSSI0_MAX 226
#define ARDF_LNA_OFF_ATTEN_DB_VHF 44 // VHF: signal with input lna off is very roughly about 44 dB lower. todo: make calibrateable
#define ARDF_LNA_OFF_ATTEN_DB_UHF 29 // UHF: signal with input lna off is very roughly about 29 dB lower. todo: make calibrateable
#define ARDF_LNA_OFF_WITH_GAIN_GAINIDX 3 // gain index in lna off with gain mode. 3 => 15dB

#define ARDF_CLOCK_CORR_TICKS_PER_MIN (+00) // default clock correction
#define ARDF_LNA_OFF_ATTEN_DB() (gRxVfo->freq_config_RX.Frequency < 28000000 ? ARDF_LNA_OFF_ATTEN_DB_VHF : ARDF_LNA_OFF_ATTEN_DB_UHF)

//#define ARDF_ENABLE_SHOW_DEBUG_DATA



typedef struct
{
    uint16_t reg_val;
    int8_t   gain_dB;
} __attribute__((packed)) t_ardf_gain_table;



typedef enum
{
   ARDF_NO_GAIN_CHEAT,
   ARDF_INT_LNA_OFF_WITH_GAIN,
   ARDF_INT_LNA_OFF,
   ARDF_HARMONIC_2,
   ARDF_HARMONIC_3
} t_ardf_gain_cheat_type;



extern const t_ardf_gain_table ardf_gain_table[];
extern const char * const ardf_rssi2distance[];

extern uint8_t               ardf_gain_index[2][ARDF_NUM_FOX_MAX];
extern t_ardf_gain_cheat_type ardf_type_gain_cheat[2][ARDF_NUM_FOX_MAX];

extern volatile uint32_t     gARDFTime10ms;
extern volatile uint32_t     gARDFCnt10ms;
extern volatile uint32_t     gARDFCnt10msCorr;
extern uint32_t              gARDFFoxDuration10ms;
extern uint32_t              gARDFFoxDuration10ms_corr;
extern uint8_t               gARDFNumFoxes;
extern uint8_t               gARDFActiveFox;
extern uint8_t               gARDFGainRemember;
extern uint8_t               gARDFCycleEndBeep_s;
extern bool                  gARDFDFSimpleMode;
extern bool                  gARDFPlayBeep;
extern unsigned int          gARDFRssiMax;
extern uint8_t               gARDFMemModeFreqToggleCnt_s;
extern bool                  gARDFRequestSaveEEPROM;
extern int16_t               gARDFClockCorrAddTicksPerMin;
extern uint32_t              gARDFGainCheatBaseFrequency[2];
extern uint16_t              gARDFRssi0At100m;
extern int16_t               gRssi0Max;
extern int16_t               gARDFDistanceIdx;

#ifdef ARDF_ENABLE_SHOW_DEBUG_DATA
extern int16_t               gARDFdebug;
extern uint32_t              gARDFdebug2;
#endif



extern void ARDF_10ms(void);
extern void ARDF_500ms(void);
extern void ARDF_init(void);
extern void ARDF_GainIncr(void);
extern void ARDF_GainDecr(void);
extern uint8_t ARDF_GetGainIndex(uint8_t vfo);
extern bool ARDF_ActVfoHasGainRemember(uint8_t vfo);
extern void ARDF_ActivateGainIndex(void);
extern int32_t ARDF_GetRestTime_s(void);
extern int8_t ARDF_GetGainDiff(void);
extern int8_t ARDF_GetGainDB(void);
extern void ARDF_DoGainCheat(void);
extern void ARDF_UndoGainCheat(void);
extern void ARDF_StopGainCheatFox(void);
extern void ARDF_StopGainCheatVfo(void);
extern void ARDF_DisableGainCheat(void);
extern t_ardf_gain_cheat_type ARDF_ActiveGainCheatType(uint8_t vfo);

#endif // /ENABLE_ARDF

#endif // /APP_ARDF_H
