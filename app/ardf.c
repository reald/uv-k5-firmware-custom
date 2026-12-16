/* Copyright 2024 Dennis Real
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

#ifdef ENABLE_ARDF

#include "ARMCM0.h"
#include "app/ardf.h"
#include "driver/bk4819.h"
#include "driver/system.h"
#include "audio.h"
#include "misc.h"
#include "settings.h"
#include "ui/main.h"
#include "ui/ui.h"
#include "ui/ardf.h"



#define ARDF_ORIG_GAIN_DB -7 // taken over from AM_FIX



uint8_t ardf_gain_index[2][ARDF_NUM_FOX_MAX];
t_ardf_gain_cheat_type ardf_type_gain_cheat[2][ARDF_NUM_FOX_MAX];

// {0x03BE, -7},   //  0 .. 3 5 3 6 ..   0dB  -4dB  0dB  -3dB ..  -7dB original
const t_ardf_gain_table ardf_gain_table[] =
{
   /* new measurement uv-k5+ 251215 */
   {0x0000, -79.0}, // 0: 0, -79dB
   {0x0109, -74.0}, // 1: 265, -74dB
   {0x0148, -69.0}, // 2: 328, -69dB
   {0x012A, -64.0}, // 3: 298, -64dB
   {0x0104, -59.0}, // 4: 260, -59dB
   {0x000E, -54.0}, // 5: 14, -54dB
   {0x020D, -49.0}, // 6: 525, -49dB
   {0x020F, -44.0}, // 7: 527, -44dB
   {0x0057, -39.0}, // 8: 87, -39dB
   {0x008D, -34.0}, // 9: 141, -34dB
   {0x00C6, -29.0}, // 10: 198, -29dB
   {0x02FB, -24.0}, // 11: 763, -24dB
   {0x03EB, -19.0}, // 12: 1003, -19dB
   {0x03D4, -14.0}, // 13: 980, -14dB
   {0x03FC, -9.0}, // 14: 1020, -9dB
   {0x03FE, -4.0}, // 15: 1022, -4dB
   {0x03FF, 0.0}, // 16: 1023, 0dB
};


// attenuation model (forest): 30 dB signal difference is factor 10 in distance
// 30 dB => 6 gain steps (of 5 dB)
// distance factor would be: nthroot(10, 6) = 1.4678
const char * const ardf_rssi2distance [] = {"10m", "15m", "20m", "30m", "50m", "70m", "100", "150", "200", "300", "500", "700", "1km", "1k5", "2km", "3km", "xxx"}; // simplified distances!

#define RSSI2DISTANCE_100M_IDX 6



volatile uint32_t gARDFTime10ms = 0;
volatile uint32_t gARDFCnt10ms = 0;
volatile uint32_t gARDFCnt10msCorr = 0;
uint32_t          gARDFFoxDuration10ms = ARDF_DEFAULT_FOX_DURATION;  /* 60s * 100 ticks per second */
uint32_t          gARDFFoxDuration10ms_corr = ARDF_DEFAULT_FOX_DURATION;
uint8_t           gARDFNumFoxes = ARDF_DEFAULT_NUM_FOXES;
uint8_t           gARDFActiveFox = 0;
uint8_t           gARDFGainRemember = ARDF_DEFAULT_GAIN_REMEMBER; /* remember gain on VFO 1 by default. */
uint8_t           gARDFCycleEndBeep_s = ARDF_DEFAULT_CYCLE_END_BEEP_S;
bool              gARDFDFSimpleMode = false;
bool              gARDFPlayBeep = false;
unsigned int      gARDFRssiMax = 0; /* max rssi of last half second */
uint8_t           gARDFMemModeFreqToggleCnt_s = 0; /* toggle memory bank/frequency display every x s */
bool              gARDFRequestSaveEEPROM = false;
int16_t           gARDFClockCorrAddTicksPerMin = ARDF_CLOCK_CORR_TICKS_PER_MIN;
uint32_t          gARDFGainCheatBaseFrequency[2] = {0, 0};
uint16_t          gARDFRssi0At100m = 0;
int16_t           gRssi0Max = 0;
int16_t           gARDFDistanceIdx = -1;

#ifdef ARDF_ENABLE_SHOW_DEBUG_DATA
int16_t           gARDFdebug = 0;
uint32_t          gARDFdebug2 = 0;
#endif

static uint8_t    last_vfo = 0;
static uint16_t   rssimaxhold_cnt = 0;
static bool       endSigPlayed = false;


static void ARDF_SetRxFrequency(uint32_t freq)
{
   // expected freq resolution 10 Hz
   gRxVfo->freq_config_RX.Frequency = freq;
   BK4819_SetFrequency(freq);

   uint16_t reg = BK4819_ReadRegister(BK4819_REG_30);
   BK4819_WriteRegister(BK4819_REG_30, reg & ~BK4819_REG_30_ENABLE_VCO_CALIB);
   BK4819_WriteRegister(BK4819_REG_30, reg);

   return;
}



static uint32_t ARDF_GetGainCheatFrequency(t_ardf_gain_cheat_type type)
{
   uint32_t factor = 1; // LNA off modes use base frequency (as no cheat)

   if ( type == ARDF_HARMONIC_2 )
   {
      factor = 2;
   }
   else if ( type == ARDF_HARMONIC_3 )
   {
      factor = 3;
   }

   return (gARDFGainCheatBaseFrequency[gEeprom.RX_VFO] * factor) / 10;
}



static void ARDF_PlayBeep(BEEP_Type_t beep)
{
   gARDFPlayBeep = true;
   AUDIO_PlayBeep(beep);
   gARDFPlayBeep = false;

   return;
}



static bool ARDF_IsRxFrequencyAllowed(uint32_t freq)
{
   // expected freq resolution 10 Hz
   if ( RX_freq_check(freq) < 0 )
   {
      // invalid frequency
      ARDF_PlayBeep( BEEP_500HZ_60MS_DOUBLE_BEEP_OPTIONAL );
      return false;
   }

   return true;
}



static void ARDF_DisableInputLNA(void)
{
   BK4819_ToggleGpioOut(BK4819_GPIO4_PIN32_VHF_LNA, false);
   BK4819_ToggleGpioOut(BK4819_GPIO3_PIN31_UHF_LNA, false);

   return;
}



static void ARDF_ChangeGainCheat(t_ardf_gain_cheat_type oldtype, t_ardf_gain_cheat_type newtype)
{
   uint8_t vfo = gEeprom.RX_VFO;
   uint8_t activefox = gARDFActiveFox;
   uint32_t frequency10Hz = 0;

   if ( ARDF_ActVfoHasGainRemember(vfo) == false )
   {
      // do not remember fox gains on this vfo
      activefox = 0;
   }

   if ( (oldtype == ARDF_NO_GAIN_CHEAT) && (newtype != ARDF_NO_GAIN_CHEAT) )
   {
      // gain cheat freshly activated. save base frequency
      gARDFGainCheatBaseFrequency[vfo] = gRxVfo->freq_config_RX.Frequency * 10;
   }

   // calculate new frequency
   frequency10Hz = ARDF_GetGainCheatFrequency(newtype);

   if ( !ARDF_IsRxFrequencyAllowed(frequency10Hz) )
   {
      // new frequency not possible. don't change mode
      return;
   }

   // change frequency
   ARDF_SetRxFrequency(frequency10Hz);
   // not gRequestSaveChannel = 1 because gain cheat must not be saved!

   // change amplifier settings

   if ( (newtype == ARDF_INT_LNA_OFF_WITH_GAIN) || (newtype == ARDF_INT_LNA_OFF) )
   {
      ARDF_DisableInputLNA();
      ardf_gain_index[vfo][activefox] = (newtype == ARDF_INT_LNA_OFF_WITH_GAIN) ? ARDF_LNA_OFF_WITH_GAIN_GAINIDX : 0;
   }
   else
   {
      // set LNA for new frequency
      BK4819_PickRXFilterPathBasedOnFrequency(frequency10Hz);
      ardf_gain_index[vfo][activefox] = 0;
   }

   // update gain cheat type
   ardf_type_gain_cheat[vfo][activefox] = newtype;

   return;
}



static void ARDF_UpdatePredictedDistIdx(void)
{
   const int16_t invalid_idx = -1;
   const int16_t last_idx = (int16_t)(ARRAY_SIZE(ardf_rssi2distance)) - 1;
   static int16_t last_rssi2distance_idx = ARRAY_SIZE(ardf_rssi2distance) - 1;
   int16_t rssi2distance_idx = RSSI2DISTANCE_100M_IDX;

   // index relative to 100m reference
   int16_t Rssi0DiffTo100mRef = (int16_t)(gARDFRssi0At100m) - gRssi0Max;
   int16_t steps = (Rssi0DiffTo100mRef >= 0) ? ((Rssi0DiffTo100mRef + 5) / 10) : -((-Rssi0DiffTo100mRef + 5) / 10); //   add +5 to avoid rounding to 0 between -10 and 10. /10 = 5dB/step * 2 bit/dB

   rssi2distance_idx += steps;

   rssi2distance_idx = LIMIT_TO_RANGE( rssi2distance_idx, 0, last_idx );

   // threshold for gain cheat
   int16_t rssi_thres_min = (int16_t)(gARDFRssi0At100m) - (last_idx - RSSI2DISTANCE_100M_IDX) * 10; // rssi threshold for invalid index (weak signal) without gaincheat. *10 = 5dB/step * 2 bit/dB
   int16_t rssi0_raw_max = gRssi0Max - 2 * ARDF_LNA_OFF_ATTEN_DB();

   if ( (gRssi0Max == 0)
        || (rssi2distance_idx == last_idx)
        || ( (ARDF_ActiveGainCheatType(gEeprom.RX_VFO) != ARDF_NO_GAIN_CHEAT) && (rssi0_raw_max < rssi_thres_min) )
      )
   {
      // signal was too weak for a distance prediction
      rssi2distance_idx = invalid_idx;
   }

   if ( (last_rssi2distance_idx == invalid_idx) // was invalid before? then pass new (even invalid)
        || ( (rssi2distance_idx != invalid_idx) && (rssi2distance_idx < last_rssi2distance_idx) ) // stronger signals shall pass immediately
        || ( (rssi2distance_idx != invalid_idx) && (last_rssi2distance_idx != invalid_idx) && ((rssi2distance_idx - last_rssi2distance_idx) <= 2) ) // only 2 steps at once are allowed for weaker signals
      )
   {
      // stronger signal or not much weaker
      gARDFDistanceIdx = rssi2distance_idx;
   }
   else
   {
      // delay weaker signal (might be just the gap between morse code beeps)
   }

   last_rssi2distance_idx = rssi2distance_idx;
}



void ARDF_10ms(void)
{
   static uint8_t vfo_change_gaincheat_delay = 0;

   uint8_t vfo = gEeprom.RX_VFO;
   uint8_t activefox = gARDFActiveFox;

   rssimaxhold_cnt++;

   if ( ARDF_ActVfoHasGainRemember(vfo) == false )
   {
      // do not remember fox gains on this vfo
      activefox = 0;
   }

   if ( vfo != last_vfo )
   {
      // vfo swapped
      vfo_change_gaincheat_delay++;
   }
   else if ( (vfo == last_vfo) && (vfo_change_gaincheat_delay != 0) )
   {
      // vfo changed back early. reset counter
      vfo_change_gaincheat_delay = 0;
   }


   if ( vfo_change_gaincheat_delay >= 10 ) // must be at least 6
   {
      // workaround: do gain cheat has to be delayed after vfo change.
      // close to strong transmitters devices will not receive anything if gain cheat happens too fast after vfo change

      if ( (gSetting_ARDFEnable)
           && (ardf_type_gain_cheat[vfo][activefox] != ARDF_NO_GAIN_CHEAT) )
      {
         ARDF_DoGainCheat(); // vfo changed and new vfo has gain cheat on. activate it
         ARDF_ActivateGainIndex();
      }
      last_vfo = vfo;
      vfo_change_gaincheat_delay = 0;
   }

   if ( gARDFTime10ms >= gARDFFoxDuration10ms_corr )
   {
      // new fox cycle
      __disable_irq();
      gARDFTime10ms %= gARDFFoxDuration10ms_corr;
      __enable_irq();

      // help variable for clock calibration
      if ( gARDFFoxDuration10ms >= gARDFFoxDuration10ms_corr )
      {
         // internal clock too slow. add not seen ticks
         __disable_irq();
         gARDFCnt10msCorr += (gARDFFoxDuration10ms - gARDFFoxDuration10ms_corr);
         __enable_irq();
      }
      else
      {
         // internal clock too fast. subtract additional ticks
         __disable_irq();
         gARDFCnt10msCorr -= (gARDFFoxDuration10ms_corr - gARDFFoxDuration10ms);
         __enable_irq();
      }

      endSigPlayed = false;

      // clean up old fox: undo gain cheat if active.
      // only necessary if gain remember is active, because without gain remember the gain setting is kept for next fox
      if ( (gSetting_ARDFEnable)
           && (ARDF_ActVfoHasGainRemember(vfo) != false)
           && (ardf_type_gain_cheat[vfo][gARDFActiveFox] != ARDF_NO_GAIN_CHEAT)
           && (vfo_change_gaincheat_delay == 0) ) // vfo not changed shortly. (undo gain cheat would already been done in COMMON_SwitchVFOs() )
      {
         ARDF_UndoGainCheat(); // undo gain cheat. gain cheat will be restored if fox becomes active again
      }

      // switch to next fox
      if ( (gARDFActiveFox + 1) >= gARDFNumFoxes ) // gARDFNumFoxes can be 0 if timing is disabled
      {
         gARDFActiveFox = 0;
      }
      else
      {
         gARDFActiveFox++;
      }

      if ( gSetting_ARDFEnable )
      {
         // restore gain cheat if gain remember is active. only necessary if gain remember is active, because without gain remember the gain setting is kept for next fox
         if ( (ARDF_ActVfoHasGainRemember(vfo) != false)
              && (ardf_type_gain_cheat[vfo][gARDFActiveFox] != ARDF_NO_GAIN_CHEAT)
              && (vfo_change_gaincheat_delay == 0) ) // vfo not changed shortly
         {
            ARDF_DoGainCheat();
         }

         // recall last gain index if needed
         ARDF_ActivateGainIndex();

      }

      if ( gScreenToDisplay == DISPLAY_ARDF )
      {
         // update complete screen
         UI_DisplayARDF();
      }

   }

   if ( (gScreenToDisplay == DISPLAY_ARDF) && ( (gARDFTime10ms % 20) == 0) )
   {
      // update most important values ~5 times per second
      if ( gARDFNumFoxes > 0 )
      {
         UI_DisplayARDF_Timer();
      }

      UI_DisplayARDF_RSSI();

#ifdef ARDF_ENABLE_SHOW_DEBUG_DATA
      UI_DisplayARDF_Debug();
#else
      center_line = CENTER_LINE_RSSI;

      if ( gARDFDFSimpleMode != false )
      {
         UI_DisplayARDF_RSSIBar_Simple(3);
      }
      else if( !(gLowBattery && !gLowBatteryConfirmed) )
      {
         UI_DisplayARDF_RSSIBar(true);
      }
#endif

      if ( rssimaxhold_cnt >= 80 )
      {
         // reset max level after 0.8s
         gRssi0Max = ((int16_t)gARDFRssiMax) - 2 * ( ardf_gain_table[ ARDF_GetGainIndex(gEeprom.RX_VFO) ].gain_dB - ardf_gain_table[0].gain_dB ) ; // 0.5 dB/bit

         if ( ARDF_ActiveGainCheatType(gEeprom.RX_VFO) != ARDF_NO_GAIN_CHEAT )
         {
            gRssi0Max += 2 * ARDF_LNA_OFF_ATTEN_DB(); // 0.5 dB/bit. lna off and harmonics: signal appears to be approx. xx dB lower, compensate
         }

         if ( gRssi0Max < 0 )
         {
            gRssi0Max = 0;
         }
         ARDF_UpdatePredictedDistIdx();

         // reset max level
         gARDFRssiMax = BK4819_GetRSSI();
         rssimaxhold_cnt = 0;
      }
      UI_DisplayARDF_Distance(true); // update more often than 0.8s because of timer in same line

   }

   if ( (gScreenToDisplay == DISPLAY_ARDF) && ( (gARDFTime10ms % 5) == 0) )
   {
      // update every 50 ms
      unsigned int rssi = BK4819_GetRSSI();
      if ( rssi > gARDFRssiMax )
      {
         gARDFRssiMax = rssi;
         rssimaxhold_cnt = 0;
      }
   }

}



void ARDF_500ms(void)
{
   static uint8_t u8Secnd = 0;

   if ( gSetting_ARDFEnable && gScreenToDisplay==DISPLAY_MAIN )
   {
      // switch to ardf screen
      GUI_SelectNextDisplay(DISPLAY_ARDF);
   }
   else if ( !gSetting_ARDFEnable && gScreenToDisplay==DISPLAY_ARDF )
   {
      // ARDF is off now. switch back to main screen
      GUI_SelectNextDisplay(DISPLAY_MAIN);
   }


   u8Secnd++;

   if ( u8Secnd >= 2 )
   {

      // update status bar every second
      gUpdateStatus = 1;
      u8Secnd = 0;

      // counter for memory mode / frequency display toggle
      gARDFMemModeFreqToggleCnt_s++;

      if ( (gScreenToDisplay==DISPLAY_ARDF)
            && (gARDFMemModeFreqToggleCnt_s == ARDF_MEM_MODE_FREQ_TOGGLE_S) )
      {
         // screen update only really necessary in memory mode
         UI_DisplayARDF_FreqCh();
      }
      else if ( (gScreenToDisplay==DISPLAY_ARDF)
                 && (gARDFMemModeFreqToggleCnt_s >= (2 * ARDF_MEM_MODE_FREQ_TOGGLE_S)) )
      {
         gARDFMemModeFreqToggleCnt_s = 0;
         // screen update only really necessary in memory mode
         UI_DisplayARDF_FreqCh();
      }


      // generate fox cycle end signal

      if ( (gScreenToDisplay==DISPLAY_ARDF)
           && (gARDFNumFoxes > 0)
           && (gARDFCycleEndBeep_s != 0)
           && (ARDF_GetRestTime_s() <= gARDFCycleEndBeep_s)
           && endSigPlayed == false )
      {
         ARDF_PlayBeep( BEEP_880HZ_60MS_TRIPLE_BEEP );
         endSigPlayed = true;
      }

   }

   if ( gARDFRequestSaveEEPROM != false )
   {
      // save ARDF settings to eeprom
      gARDFRequestSaveEEPROM = false;
      SETTINGS_SaveARDF();
   }

}



void ARDF_init(void)
{
   uint8_t gain_index = ARDF_GAIN_INDEX_DEFAULT;

   if ( gARDFDFSimpleMode != false )
   {
      gain_index = ARDF_GAIN_INDEX_DF_SIMPLE;
   }

   for ( uint8_t i=0; i<ARDF_NUM_FOX_MAX; i++ )
   {
      // default gain index
      ardf_gain_index[0][i] = gain_index;
      ardf_gain_index[1][i] = gain_index;

      // no gain cheat by default
      ardf_type_gain_cheat[0][i] = ARDF_NO_GAIN_CHEAT;
      ardf_type_gain_cheat[1][i] = ARDF_NO_GAIN_CHEAT;
   }

   last_vfo = gEeprom.RX_VFO;

}



void ARDF_GainIncr(void)
{
   uint8_t vfo = gEeprom.RX_VFO;
   uint8_t activefox = gARDFActiveFox;

   if ( ARDF_ActVfoHasGainRemember(vfo) == false )
   {
      // do not remember fox gains on this vfo
      activefox = 0;
   }


   if ( ardf_type_gain_cheat[vfo][activefox] != ARDF_NO_GAIN_CHEAT )
   {
      // reduce gain cheat
      ARDF_ChangeGainCheat( ardf_type_gain_cheat[vfo][activefox], ardf_type_gain_cheat[vfo][activefox] - 1 );
   }
   else if ( ardf_gain_index[vfo][activefox] < (sizeof(ardf_gain_table)/sizeof(t_ardf_gain_table) - 1) )
   {
      // normal gain increase
      ardf_gain_index[vfo][activefox]++;
   }
   else
   {
      // upper boundary already reached. do nothing
   }

   return;
}



void ARDF_GainDecr(void)
{
   uint8_t vfo = gEeprom.RX_VFO;
   uint8_t activefox = gARDFActiveFox;

   if ( ARDF_ActVfoHasGainRemember(vfo) == false )
   {
      // do not remember fox gains on this vfo
      activefox = 0;
   }


   if ( (ardf_gain_index[vfo][activefox] > 0) && (ardf_type_gain_cheat[vfo][activefox] == ARDF_NO_GAIN_CHEAT) )
   {
      // normal gain decrease
      ardf_gain_index[vfo][activefox]--;
   }
   else if ( (gSetting_ARDFEnable != false)
             && (gARDFDFSimpleMode == false)
             && (ardf_type_gain_cheat[vfo][activefox] < ARDF_HARMONIC_3 )
           )
   {
      // increase gain cheat if ardf enabled (but not in DF simple)
      ARDF_ChangeGainCheat( ardf_type_gain_cheat[vfo][activefox], ardf_type_gain_cheat[vfo][activefox] + 1 );
   }
   else
   {
      // gain cheat disabled or min gain finally reached. do nothing.
   }

   return;
}



uint8_t ARDF_GetGainIndex(uint8_t vfo)
{
   if ( ARDF_ActVfoHasGainRemember(vfo) == false )
   {
      // remember fox gains not on this vfo
      return ardf_gain_index[vfo][0];
   }
   else
   {
      return ardf_gain_index[vfo][gARDFActiveFox];
   }

}



bool ARDF_ActVfoHasGainRemember(uint8_t vfo)
{
   /* "OFF", 0
      "VFO A", 1
      "VFO B", 2
      "BOTH" 3 */

   if ( (vfo+1) & gARDFGainRemember )
   {
      return true;
   }
   else
   {
      return false;
   }

}



void ARDF_ActivateGainIndex(void)
{
   if ( !gSetting_ARDFEnable )
   {
      return;
   }

   BK4819_WriteRegister( BK4819_REG_13, ardf_gain_table[ ARDF_GetGainIndex(gEeprom.RX_VFO) ].reg_val );
   gARDFRssiMax = 0;
   rssimaxhold_cnt = 0;
   gUpdateDisplay = true;

   return;
}



int32_t ARDF_GetRestTime_s(void)
{
   int32_t rest = 0;
   int32_t duration = (int32_t)gARDFFoxDuration10ms;
   int32_t time     = (int32_t)gARDFTime10ms;
   int32_t corr     = (int32_t)gARDFFoxDuration10ms_corr;

   if ( (corr <= 0) || (duration <= 0) )
   {
      // invalid values
      return 0;
   }

   rest = (duration - time) - ((time * (duration - corr)) / corr);

   if ( rest < 0 )
   {
      rest = 0;
   }

   return rest / 100;
}



int8_t ARDF_GetGainDiff(void)
{
   int8_t gaindiff = ARDF_ORIG_GAIN_DB - ardf_gain_table[ ARDF_GetGainIndex(gEeprom.RX_VFO) ].gain_dB;

   if ( ARDF_ActiveGainCheatType(gEeprom.RX_VFO) != ARDF_NO_GAIN_CHEAT )
   {
      gaindiff += ARDF_LNA_OFF_ATTEN_DB();
   }

   return gaindiff;
}



int8_t ARDF_GetGainDB(void)
{
   return ardf_gain_table[ ARDF_GetGainIndex(gEeprom.RX_VFO) ].gain_dB - ardf_gain_table[0].gain_dB; // treat highest attenuation as reference, so less attenuation is more gain
}



void ARDF_DoGainCheat(void)
{
   // activates gain cheat again
   const uint8_t vfo = gEeprom.RX_VFO;
   const t_ardf_gain_cheat_type active_gain_cheat_type = ARDF_ActiveGainCheatType(vfo);
   uint8_t activefox = gARDFActiveFox;

   if ( ARDF_ActVfoHasGainRemember(vfo) == false )
   {
      // do not remember fox gains on this vfo
      activefox = 0;
   }


   switch ( active_gain_cheat_type )
   {
      case ARDF_NO_GAIN_CHEAT:
         // gain cheat not active, nothing to do
         return;

      case ARDF_INT_LNA_OFF_WITH_GAIN:
      case ARDF_INT_LNA_OFF:
         ARDF_DisableInputLNA();
         ardf_gain_index[vfo][activefox] = (active_gain_cheat_type == ARDF_INT_LNA_OFF_WITH_GAIN) ? ARDF_LNA_OFF_WITH_GAIN_GAINIDX : 0;

         return;

      default:
         // harmonics
         break;
   }

   // calculate new frequency
   const uint32_t frequency10Hz = ARDF_GetGainCheatFrequency(active_gain_cheat_type);

   if ( !ARDF_IsRxFrequencyAllowed(frequency10Hz) )
   {
      // new frequency not possible. should never happen because ARDF_ChangeGainCheat() will check before activating new ActiveGainCheatType
      return;
   }

   // change frequency
   ARDF_SetRxFrequency(frequency10Hz);
   // not gRequestSaveChannel = 1 because gain cheat must not be saved!

   BK4819_PickRXFilterPathBasedOnFrequency(frequency10Hz);

   return;
}



void ARDF_UndoGainCheat(void)
{
   // disables gain cheat temporary but stays in gain cheat mode
   uint8_t vfo = gEeprom.RX_VFO;
   uint8_t activefox = gARDFActiveFox;

   if ( ARDF_ActVfoHasGainRemember(vfo) == false )
   {
      // do not remember fox gains on this vfo
      activefox = 0;
   }

   switch ( ARDF_ActiveGainCheatType(vfo) )
   {
      case ARDF_NO_GAIN_CHEAT:
         // gain cheat not active, nothing to do
         return;

      case ARDF_INT_LNA_OFF_WITH_GAIN:
      case ARDF_INT_LNA_OFF:
         // reactivate LNA
         BK4819_PickRXFilterPathBasedOnFrequency(gARDFGainCheatBaseFrequency[vfo] / 10);
         ardf_gain_index[vfo][activefox] = 0;

         return;

      case ARDF_HARMONIC_2:
      case ARDF_HARMONIC_3:
         // undo harmonic. base frequency is valid return freq
         const uint32_t frequency10Hz = ARDF_GetGainCheatFrequency(ARDF_NO_GAIN_CHEAT);

         ARDF_SetRxFrequency(frequency10Hz);
         // not gRequestSaveChannel = 1 because gain cheat must not be saved!

         BK4819_PickRXFilterPathBasedOnFrequency(frequency10Hz);

         break;
   }

   return;

}



void ARDF_StopGainCheatFox(void)
{
   // stop gain cheat permanently if active for the current fox

   uint8_t vfo = gEeprom.RX_VFO;
   uint8_t activefox = gARDFActiveFox;

   if ( ARDF_ActVfoHasGainRemember(vfo) == false )
   {
      // do not remember fox gains on this vfo
      activefox = 0;
   }

   if ( (gSetting_ARDFEnable) && (ARDF_ActiveGainCheatType(vfo) != ARDF_NO_GAIN_CHEAT) )
   {
      // gain cheat active. disable.
      ARDF_UndoGainCheat();

      ardf_type_gain_cheat[vfo][activefox] = ARDF_NO_GAIN_CHEAT;
      ardf_gain_index[vfo][activefox] = 0;

      ARDF_ActivateGainIndex();
   }

   return;
}



void ARDF_StopGainCheatVfo(void)
{
   // stop gain cheat permanently if active for the current vfo

   uint8_t vfo = gEeprom.RX_VFO;

   if ( (gSetting_ARDFEnable) && (ARDF_ActiveGainCheatType(vfo) != ARDF_NO_GAIN_CHEAT) )
   {
      // gain cheat active at the moment. disable it.
      ARDF_UndoGainCheat();
   }

   for (int i = 0; i < ARDF_NUM_FOX_MAX; i++ )
   {
      // disable gain cheat on this vfo
      if ( ardf_type_gain_cheat[vfo][i] != ARDF_NO_GAIN_CHEAT )
      {
         ardf_type_gain_cheat[vfo][i] = ARDF_NO_GAIN_CHEAT;
         ardf_gain_index[vfo][i] = 0;
      }
   }

   ARDF_ActivateGainIndex();

   return;
}



void ARDF_DisableGainCheat(void)
{
   // disable any gain cheat

   uint8_t vfo = gEeprom.RX_VFO;

   if ( (gSetting_ARDFEnable) && (ARDF_ActiveGainCheatType(vfo) != ARDF_NO_GAIN_CHEAT) )
   {
      // gain cheat currently active. stop it.
      ARDF_UndoGainCheat();
   }

   for ( int i = 0; i < ARDF_NUM_FOX_MAX; i++ )
   {
      // disable gain cheat completely
      if ( ardf_type_gain_cheat[0][i] != ARDF_NO_GAIN_CHEAT )
      {
         ardf_type_gain_cheat[0][i] = ARDF_NO_GAIN_CHEAT;
         ardf_gain_index[0][i] = 0;
      }

      if ( ardf_type_gain_cheat[1][i] != ARDF_NO_GAIN_CHEAT )
      {
         ardf_type_gain_cheat[1][i] = ARDF_NO_GAIN_CHEAT;
         ardf_gain_index[1][i] = 0;
      }
   }

   ARDF_ActivateGainIndex();

   return;
}



t_ardf_gain_cheat_type ARDF_ActiveGainCheatType(uint8_t vfo)
{
   // get gain cheat type of active fox for given vfo

   uint8_t activefox = gARDFActiveFox;

   if ( ARDF_ActVfoHasGainRemember(vfo) == false )
   {
      // do not remember fox gains on this vfo
      activefox = 0;
   }

   return ardf_type_gain_cheat[vfo][activefox];

}



#endif
