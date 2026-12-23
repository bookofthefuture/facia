# ZombieVerter parameter snapshot

Generated from `include/param_prj.h` of Tom's fork [bookofthefuture/zombieverter](https://github.com/bookofthefuture/zombieverter)
master `a81223b` (2026-10-25), firmware **v2.42A** (= tag `v2.42A-rc1` plus a README change).
Compared with upstream Stm32-vcu master v2.41A it adds the 12 V battery parameters `allowWakeup`, `minVolts`, `uauxGain`,
`wakeupMin` (IDs 157-160), the values `maintainWakeups` / `minsUntilAllowedAgain` (2124/2125) and a ninth vehicle type.

**A snapshot for reference only.** Tom runs edge builds that add, remove and renumber entries: the app must download
the parameter JSON from the VCU (see [`README.md`](README.md)) and address parameters by the unique ID in the `id` column,
never by position.

Enum units list the allowed values. Values are signed 32-bit fixed point with 5 fractional bits (raw / 32).
Some defaults lie outside min/max in the source (e.g. `GP12VInFunc` default 12, max 5); copied as they are.

## Parameters (settable, saved to flash with the save command): 135

| Category | Name | Unit / values | Min | Max | Default | ID |
|---|---|---|---|---|---|---|
| 12V Battery | uauxGain |  | 0 | 500 | 210 | 157 |
| 12V Battery | minVolts | V | 11 | 13 | 12 | 158 |
| 12V Battery | allowWakeup | 0=Off, 1=On, 2=na | 0 | 1 | 0 | 159 |
| 12V Battery | wakeupMin | Mins | 0 | 20 | 0 | 160 |
| Battery Management | BMS_Timeout | sec | 1 | 120 | 10 | 91 |
| Battery Management | BMS_VminLimit | V | 0 | 10 | 3.0 | 92 |
| Battery Management | BMS_VmaxLimit | V | 0 | 10 | 4.2 | 93 |
| Battery Management | BMS_TminLimit | °C | -100 | 100 | 5 | 94 |
| Battery Management | BMS_TmaxLimit | °C | -100 | 100 | 50 | 95 |
| Charger Control | BattCap | kWh | 0.1 | 250 | 22 | 38 |
| Charger Control | Voltspnt | V | 0 | 1000 | 395 | 40 |
| Charger Control | Pwrspnt | W | 0 | 12000 | 1500 | 41 |
| Charger Control | CCS_ICmd | A | 0 | 150 | 0 | 42 |
| Charger Control | CCS_ILim | A | 0 | 350 | 100 | 43 |
| Charger Control | CCS_SOCLim | % | 0 | 100 | 80 | 44 |
| Charger Control | Chgctrl | 0=Enable, 1=Disable, 2=Timer | 0 | 2 | 0 | 45 |
| Charger Control | IdcTerm | A | 0 | 150 | 0 | 56 |
| Charger Control | SOCFC | % | 0 | 100 | 50 | 79 |
| Charger Control | ChgAcVolt | Vac | 0 | 250 | 240 | 120 |
| Charger Control | ChgEff | % | 0 | 100 | 90 | 121 |
| Charger Control | ConfigFoccci | 0=Off, 1=On, 2=na | 0 | 1 | 0 | 133 |
| Communication | CAN3Speed | 0=k33.3, 1=k500, 2=k100 | 0 | 2 | 0 | 77 |
| Contactor Control | udcsw | V | 0 | 1000 | 330 | 32 |
| Contactor Control | cruiselight | 0=Off, 1=On, 2=na | 0 | 1 | 0 | 33 |
| Contactor Control | errlights | 0=Off, 4=EPC, 8=engine | 0 | 255 | 0 | 34 |
| Cruise Control | cruisestep | rpm | 1 | 1000 | 200 | 29 |
| Cruise Control | cruiseramp | rpm/100ms | 1 | 1000 | 20 | 30 |
| Cruise Control | regenlevel |  | 0 | 3 | 2 | 31 |
| DC-DC Converter | DCdc_Type | 0=NoDCDC, 1=TeslaG2, 2=DCDCElcon | 0 | 2 | 0 | 105 |
| DC-DC Converter | DCSetPnt | V | 9 | 15 | 14 | 106 |
| Gearbox Control | Gear | 0=LOW, 1=HIGH, 2=AUTO, 3=HIGHFWDLOWREV | 0 | 3 | 0 | 27 |
| Gearbox Control | OilPump | % | 0 | 100 | 50 | 28 |
| General Purpose I/O | Out1Func | 0=NoneOut, 1=ChaDeMoAlw, 2=OBCEnable, 3=HeaterEnable, 4=RunIndication,5=WarnIndication, 6=CoolantPump, 7=NegContactor, 8=BrakeLight, 9=ReverseLight, 10=BrakeVacPump, 11=CoolingFan, 12=HvActive, 13=ShiftLockNO, 14=PreHeatOut, 15=PwmTim3, 16=CpSpoof, 17=GS450pump, 18=PwmTempGauge, 19=PwmSocGauge | 0 | 14 | 6 | 80 |
| General Purpose I/O | Out2Func | 0=NoneOut, 1=ChaDeMoAlw, 2=OBCEnable, 3=HeaterEnable, 4=RunIndication,5=WarnIndication, 6=CoolantPump, 7=NegContactor, 8=BrakeLight, 9=ReverseLight, 10=BrakeVacPump, 11=CoolingFan, 12=HvActive, 13=ShiftLockNO, 14=PreHeatOut, 15=PwmTim3, 16=CpSpoof, 17=GS450pump, 18=PwmTempGauge, 19=PwmSocGauge | 0 | 14 | 7 | 81 |
| General Purpose I/O | Out3Func | 0=NoneOut, 1=ChaDeMoAlw, 2=OBCEnable, 3=HeaterEnable, 4=RunIndication,5=WarnIndication, 6=CoolantPump, 7=NegContactor, 8=BrakeLight, 9=ReverseLight, 10=BrakeVacPump, 11=CoolingFan, 12=HvActive, 13=ShiftLockNO, 14=PreHeatOut, 15=PwmTim3, 16=CpSpoof, 17=GS450pump, 18=PwmTempGauge, 19=PwmSocGauge | 0 | 14 | 3 | 82 |
| General Purpose I/O | SL1Func | 0=NoneOut, 1=ChaDeMoAlw, 2=OBCEnable, 3=HeaterEnable, 4=RunIndication,5=WarnIndication, 6=CoolantPump, 7=NegContactor, 8=BrakeLight, 9=ReverseLight, 10=BrakeVacPump, 11=CoolingFan, 12=HvActive, 13=ShiftLockNO, 14=PreHeatOut, 15=PwmTim3, 16=CpSpoof, 17=GS450pump, 18=PwmTempGauge, 19=PwmSocGauge | 0 | 14 | 0 | 83 |
| General Purpose I/O | SL2Func | 0=NoneOut, 1=ChaDeMoAlw, 2=OBCEnable, 3=HeaterEnable, 4=RunIndication,5=WarnIndication, 6=CoolantPump, 7=NegContactor, 8=BrakeLight, 9=ReverseLight, 10=BrakeVacPump, 11=CoolingFan, 12=HvActive, 13=ShiftLockNO, 14=PreHeatOut, 15=PwmTim3, 16=CpSpoof, 17=GS450pump, 18=PwmTempGauge, 19=PwmSocGauge | 0 | 14 | 0 | 84 |
| General Purpose I/O | PWM1Func | 0=NoneOut, 1=ChaDeMoAlw, 2=OBCEnable, 3=HeaterEnable, 4=RunIndication,5=WarnIndication, 6=CoolantPump, 7=NegContactor, 8=BrakeLight, 9=ReverseLight, 10=BrakeVacPump, 11=CoolingFan, 12=HvActive, 13=ShiftLockNO, 14=PreHeatOut, 15=PwmTim3, 16=CpSpoof, 17=GS450pump, 18=PwmTempGauge, 19=PwmSocGauge | 0 | 19 | 0 | 85 |
| General Purpose I/O | PWM2Func | 0=NoneOut, 1=ChaDeMoAlw, 2=OBCEnable, 3=HeaterEnable, 4=RunIndication,5=WarnIndication, 6=CoolantPump, 7=NegContactor, 8=BrakeLight, 9=ReverseLight, 10=BrakeVacPump, 11=CoolingFan, 12=HvActive, 13=ShiftLockNO, 14=PreHeatOut, 15=PwmTim3, 16=CpSpoof, 17=GS450pump, 18=PwmTempGauge, 19=PwmSocGauge | 0 | 19 | 4 | 86 |
| General Purpose I/O | PWM3Func | 0=NoneOut, 1=ChaDeMoAlw, 2=OBCEnable, 3=HeaterEnable, 4=RunIndication,5=WarnIndication, 6=CoolantPump, 7=NegContactor, 8=BrakeLight, 9=ReverseLight, 10=BrakeVacPump, 11=CoolingFan, 12=HvActive, 13=ShiftLockNO, 14=PreHeatOut, 15=PwmTim3, 16=CpSpoof, 17=GS450pump, 18=PwmTempGauge, 19=PwmSocGauge | 0 | 19 | 2 | 87 |
| General Purpose I/O | GP12VInFunc | 0=NoneIn, 1=HeatReq, 2=HVRequest, 3=DCFCRequest, 4=Switch_NoRegen,5=HVIL | 0 | 5 | 12 | 98 |
| General Purpose I/O | HVReqFunc | 0=NoneIn, 1=HeatReq, 2=HVRequest, 3=DCFCRequest, 4=Switch_NoRegen,5=HVIL | 0 | 5 | 2 | 99 |
| General Purpose I/O | GPA1Func | 0=None, 1=ProxPilot, 2=BrakeVacSensor, 3=HeaterPot | 0 | 3 | 0 | 110 |
| General Purpose I/O | GPA2Func | 0=None, 1=ProxPilot, 2=BrakeVacSensor, 3=HeaterPot | 0 | 3 | 0 | 111 |
| General Purpose I/O | ppthresh | dig | 0 | 4095 | 2500 | 114 |
| General Purpose I/O | BrkVacThresh | dig | 0 | 4095 | 2500 | 115 |
| General Purpose I/O | BrkVacHyst | dig | 0 | 4095 | 2500 | 116 |
| General Purpose I/O | DigiPot1Step | dig | 0 | 255 | 0 | 117 |
| General Purpose I/O | DigiPot2Step | dig | 0 | 255 | 0 | 118 |
| General Purpose I/O | FanTemp | °C | 0 | 100 | 40 | 134 |
| General Purpose I/O | PumpPWM | 0=GS450hOil, 1=TachoOut, 2=SpeedoOut | 0 | 2 | 0 | 135 |
| General Purpose I/O | TachoPPR | PPR | 0 | 100 | 2 | 136 |
| General Purpose I/O | PB1InFunc | 0=NoneIn, 1=HeatReq, 2=HVRequest, 3=DCFCRequest, 4=Switch_NoRegen,5=HVIL | 0 | 5 | 2 | 140 |
| General Purpose I/O | PB2InFunc | 0=NoneIn, 1=HeatReq, 2=HVRequest, 3=DCFCRequest, 4=Switch_NoRegen,5=HVIL | 0 | 5 | 2 | 141 |
| General Purpose I/O | PB3InFunc | 0=NoneIn, 1=HeatReq, 2=HVRequest, 3=DCFCRequest, 4=Switch_NoRegen,5=HVIL | 0 | 5 | 2 | 142 |
| General Setup | Inverter | 0=None, 1=Leaf_Gen1, 2=GS450H, 3=UserCAN, 4=OpenI, 5=Prius_Gen3, 6=Outlander, 7=GS300H, 8=RearOutlander | 0 | 8 | 0 | 5 |
| General Setup | Vehicle | 0=BMW_E46, 1=BMW_E6x+, 2=Classic, 3=None, 5=BMW_E39, 6=VAG, 7=Subaru, 8=BMW_E31, 9=BMW_Z3 | 0 | 9 | 0 | 6 |
| General Setup | chargemodes | 0=Off, 1=EXT_DIGI, 2=Volt_Ampera, 3=Leaf_PDM, 4=TeslaOI, 5=Out_lander, 6=Elcon | 0 | 6 | 0 | 37 |
| General Setup | interface | 0=Unused, 1=i3LIM, 2=Chademo, 3=CPC, 4=Foccci | 0 | 4 | 0 | 39 |
| General Setup | InverterCan | 0=CAN1, 1=CAN2 | 0 | 1 | 0 | 70 |
| General Setup | VehicleCan | 0=CAN1, 1=CAN2 | 0 | 1 | 1 | 71 |
| General Setup | ShuntCan | 0=CAN1, 1=CAN2 | 0 | 1 | 0 | 72 |
| General Setup | LimCan | 0=CAN1, 1=CAN2 | 0 | 1 | 0 | 73 |
| General Setup | ChargerCan | 0=CAN1, 1=CAN2 | 0 | 1 | 1 | 74 |
| General Setup | Transmission | 0=Manual, 1=Auto | 0 | 1 | 0 | 78 |
| General Setup | ShuntType | 0=None, 1=ISA, 2=SBOX, 3=VAG. 4=ISA_udcsw | 0 | 4 | 0 | 88 |
| General Setup | BMSCan | 0=CAN1, 1=CAN2 | 0 | 1 | 1 | 89 |
| General Setup | BMS_Mode | 0=Off, 1=SimpBMS, 2=TiDaisychainSingle, 3=TiDaisychainDual, 4=LeafBms, 5=RenaultKangoo33 | 0 | 5 | 0 | 90 |
| General Setup | OBD2Can | 0=CAN1, 1=CAN2 | 0 | 1 | 0 | 96 |
| General Setup | CanMapCan | 0=CAN1, 1=CAN2 | 0 | 1 | 0 | 97 |
| General Setup | DCDCCan | 0=CAN1, 1=CAN2 | 0 | 1 | 1 | 107 |
| General Setup | GearLvr | 0=None, 1=BMW_F30, 2=JLR_G1, 3=JLR_G2, 4=BMW_E65 | 0 | 4 | 0 | 108 |
| General Setup | MotActive | 0=Mg1and2, 1=Mg1, 2=Mg2, 3=BlendingMG2and1 | 0 | 3 | 0 | 129 |
| General Setup | HeaterCan | 0=CAN1, 1=CAN2 | 0 | 1 | 1 | 138 |
| General Setup | ConfigCANOI | 0=Off, 1=On, 2=na | 0 | 1 | 0 | 149 |
| General Setup | UseRS232 | 0=Off, 1=On, 2=na | 0 | 1 | 0 | 155 |
| General Setup | DriveInhibit | 0=Off,1=Plug detect | 0 | 1 | 0 | 156 |
| Heater Module | Heater | 0=None, 1=Ampera, 2=VWCoolant, 3=VWAir, 4=OutlanderCan, 5=MGCoolant, 6=PWM | 0 | 6 | 0 | 57 |
| Heater Module | Control | 0=Disable, 1=Enable, 2=Timer | 0 | 2 | 0 | 58 |
| Heater Module | HeatPwr | W | 0 | 6500 | 0 | 59 |
| Heater Module | HeatPercnt | % | 0 | 100 | 0 | 124 |
| Heater Module | HeatPotDir | 0=BelowOF,1=BelowScale, 2=AboveOF, 3=AboveScale | 0 | 4 | 0 | 150 |
| Heater Module | HeatPotOn | dig | 0 | 4095 | 0 | 151 |
| Heater Module | HeatPotFull | dig | 0 | 4095 | 0 | 152 |
| ISA Shunt Control | IsaInit | 0=Off, 1=On, 2=na | 0 | 1 | 0 | 75 |
| PWM Control | Tim3_Presc |  | 1 | 72000 | 719 | 100 |
| PWM Control | Tim3_Period |  | 1 | 100000 | 7200 | 101 |
| PWM Control | Tim3_1_OC |  | 1 | 100000 | 3600 | 102 |
| PWM Control | Tim3_2_OC |  | 1 | 100000 | 3600 | 103 |
| PWM Control | Tim3_3_OC |  | 1 | 100000 | 3600 | 104 |
| PWM Control | CP_PWM |  | 1 | 100 | 10 | 132 |
| PWM Control | DC_MaxTemp |  | 1 | 100 | 10 | 143 |
| PWM Control | DC_MinTemp |  | 1 | 100 | 0 | 144 |
| PWM Control | DC_MaxSOC |  | 1 | 100 | 10 | 145 |
| PWM Control | DC_MinSOC |  | 1 | 100 | 0 | 146 |
| RTC Module | Set_Day | 0=Sun, 1=Mon, 2=Tue, 3=Wed, 4=Thu, 5=Fri, 6=Sat | 0 | 6 | 0 | 46 |
| RTC Module | Set_Hour | Hours | 0 | 23 | 0 | 47 |
| RTC Module | Set_Min | Mins | 0 | 59 | 0 | 48 |
| RTC Module | Set_Sec | Secs | 0 | 59 | 0 | 49 |
| RTC Module | Chg_Hrs | Hours | 0 | 23 | 0 | 50 |
| RTC Module | Chg_Min | Mins | 0 | 59 | 0 | 51 |
| RTC Module | Chg_Dur | Mins | 0 | 600 | 0 | 52 |
| RTC Module | Pre_Hrs | Hours | 0 | 59 | 0 | 53 |
| RTC Module | Pre_Min | Mins | 0 | 59 | 0 | 54 |
| RTC Module | Pre_Dur | Mins | 0 | 60 | 0 | 55 |
| Throttle | potmin | dig | 0 | 4095 | 0 | 7 |
| Throttle | potmax | dig | 0 | 4095 | 4095 | 8 |
| Throttle | pot2min | dig | 0 | 4095 | 4095 | 9 |
| Throttle | pot2max | dig | 0 | 4095 | 4095 | 10 |
| Throttle | potmode | 0=SingleChannel, 1=DualChannel | 0 | 1 | 0 | 11 |
| Throttle | dirmode | 0=Button, 1=Switch, 2=ButtonReversed, 3=SwitchReversed, 4=DefaultForward | 0 | 4 | 1 | 12 |
| Throttle | throtramp | %/10ms | 0.1 | 100 | 10 | 13 |
| Throttle | throtramprpm | rpm | 0 | 20000 | 20000 | 14 |
| Throttle | revlim | rpm | 0 | 20000 | 6000 | 15 |
| Throttle | udcmin | V | 0 | 1000 | 450 | 19 |
| Throttle | udclim | V | 0 | 1000 | 520 | 20 |
| Throttle | idcmax | A | 0 | 5000 | 5000 | 21 |
| Throttle | idcmin | A | -5000 | 0 | -5000 | 22 |
| Throttle | tmphsmax | °C | 50 | 150 | 85 | 23 |
| Throttle | tmpmmax | °C | 70 | 300 | 300 | 24 |
| Throttle | throtmax | % | 0 | 100 | 100 | 25 |
| Throttle | throtmin | % | -100 | 0 | -100 | 26 |
| Throttle | regenrpm | rpm | 100 | 10000 | 1500 | 60 |
| Throttle | regenmax | % | -35 | 0 | -10 | 61 |
| Throttle | regenramp | %/10ms | 0.1 | 100 | 1 | 68 |
| Throttle | throtdead | % | 0 | 50 | 10 | 76 |
| Throttle | regenBrake | % | -35 | 0 | -10 | 122 |
| Throttle | throtmaxRev | % | 0 | 100 | 30 | 123 |
| Throttle | regenendrpm | rpm | 100 | 10000 | 100 | 126 |
| Throttle | reversemotor | 0=Off, 1=On, 2=na | 0 | 1 | 0 | 127 |
| Throttle | RegenBrakeLight | % | -100 | 0 | -15 | 128 |
| Throttle | throtrpmfilt | rpm/10ms | 0.1 | 200 | 15 | 131 |
| Throttle | revRegen | 0=Off, 1=On, 2=na | 0 | 1 | 0 | 137 |
| Throttle | DirChangeRpm | rpm | 0 | 20000 | 500 | 139 |
| Throttle | DirChange | 0=None, 1=SpeedThres, 2=SpeedBrake | 0 | 2 | 0 | 147 |

## Values (live readings, spot values): 109

| Name | Unit / values | ID |
|---|---|---|
| version | VERSTR | 2000 |
| opmode | 0=Off, 1=Run, 2=Precharge, 3=PchFail, 4=Charge, 5=Preheat, 6=12VMaintain | 2002 |
| chgtyp | 0=Off, 1=AC, 2=DCFC | 2003 |
| lasterr | errorListString | 2004 |
| status | 0=None, 1=UdcLow, 2=UdcHigh, 4=UdcBelowUdcSw, 8=UdcLim, 16=EmcyStop, 32=MProt, 64=PotPressed, 128=TmpHs, 256=WaitStart | 2005 |
| CanAct | 0=Off, 1=On, 2=na | 2107 |
| TorqDerate | 0=None, 1=UDClimLow, 2=UDClimHigh, 4=IDClimLow, 8=IDClimHigh, 16=TempLim | 2102 |
| udc | V | 2006 |
| udc2 | V | 2007 |
| udc3 | V | 2008 |
| deltaV | V | 2009 |
| INVudc | V | 2010 |
| power | kW | 2011 |
| idc | A | 2012 |
| KWh | kwh | 2013 |
| AMPh | Ah | 2014 |
| SOC | % | 2015 |
| BMS_Vmin | V | 2084 |
| BMS_Vmax | V | 2085 |
| BMS_Tavg | °C | 2103 |
| BMS_Tmin | °C | 2086 |
| BMS_Tmax | °C | 2087 |
| BMS_ChargeLim | A | 2088 |
| BMS_MaxInput | kW | 2105 |
| BMS_MaxOutput | kW | 2106 |
| BMS_MaxCharge | W | 2101 |
| BMS_Isolation | Ohm | 2104 |
| BMS_IsoMeas | mV | 2099 |
| speed | rpm | 2016 |
| Veh_Speed | kph | 2017 |
| torque | dig | 2018 |
| pot | dig | 2019 |
| pot2 | dig | 2020 |
| potbrake | dig | 2021 |
| brakepressure | dig | 2022 |
| potnom | % | 2023 |
| dir | -1=Reverse, 0=Neutral, 1=Drive, 2=Park | 2024 |
| tmphs | °C | 2028 |
| tmpm | °C | 2029 |
| tmpaux | °C | 2030 |
| uaux | V | 2031 |
| canio | 1=Cruise, 2=Start, 4=Brake, 8=Fwd, 16=Rev, 32=Bms | 2032 |
| FrontRearBal | % | 2082 |
| cruisespeed | rpm | 2033 |
| cruisestt | 0=None, 1=On, 2=Disable, 4=Set, 8=Resume | 2034 |
| din_HVreq | 0=Off, 1=On, 2=na | 2035 |
| din_start | 0=Off, 1=On, 2=na | 2036 |
| din_brake | 0=Off, 1=On, 2=na | 2037 |
| din_forward | 0=Off, 1=On, 2=na | 2038 |
| din_reverse | 0=Off, 1=On, 2=na | 2039 |
| din_bms | 0=Off, 1=On, 2=na | 2040 |
| din_12Vgp | 0=Off, 1=On, 2=na | 2071 |
| ShiftLock | 0=Off, 1=On, 2=na | 2108 |
| handbrk | 0=Off, 1=On, 2=na | 2041 |
| Gear1 | 0=Off, 1=On, 2=na | 2042 |
| Gear2 | 0=Off, 1=On, 2=na | 2043 |
| Gear3 | 0=Off, 1=On, 2=na | 2044 |
| T15Stat | 0=Off, 1=On, 2=na | 2045 |
| InvStat | 0=Off, 1=On, 2=na | 2046 |
| GearFB | 0=LOW, 1=HIGH, 2=AUTO, 3=HIGHFWDLOWREV | 2047 |
| CableLim | A | 2048 |
| PilotLim | A | 2049 |
| PlugDet | 0=Off, 1=On, 2=na | 2050 |
| PilotTyp | 0=Absent, 1=ACStd, 2=ACchg, 3=Error, 4=CCS_Not_Rdy, 5=CCS_Rdy, 6=Static | 2051 |
| CCS_I_Avail | A | 2052 |
| CCS_V_Avail | V | 2053 |
| CCS_I | A | 2054 |
| CCS_Ireq | A | 2068 |
| CCS_V | V | 2055 |
| CCS_V_Min | V | 2056 |
| CCS_V_Con | V | 2057 |
| hvChg | 0=Off, 1=On, 2=na | 2058 |
| CCS_COND | 0=NotRdy, 1=ready, 2=SWoff, 3=interruption, 4=Prech, 5=insulmon, 6=estop, 7=malfunction, 15=invalid | 2059 |
| CCS_State | s | 2060 |
| CP_DOOR | 0=CLOSED, 1=OPEN, 2=ERROR, 3=INVALID | 2061 |
| CCS_Contactor | 0=Off, 1=On, 2=na | 2062 |
| Day | 0=Sun, 1=Mon, 2=Tue, 3=Wed, 4=Thu, 5=Fri, 6=Sat | 2064 |
| Hour | H | 2065 |
| Min | M | 2066 |
| Sec | S | 2067 |
| ChgT | M | 2090 |
| U12V | V | 2070 |
| I12V | A | 2083 |
| ChgTemp | °C | 2078 |
| AC_Volts | V | 2079 |
| AC_Amps | A | 2089 |
| canctr | dig | 2091 |
| cpuload | % | 2063 |
| PPVal | dig | 2094 |
| BrkVacVal | dig | 2095 |
| HtPotVal | dig | 2110 |
| HeatReq | 0=Off, 1=On, 2=na | 2069 |
| tmpheater | °C | 2096 |
| udcheater | V | 2097 |
| powerheater | W | 2098 |
| VehLockSt | 0=Off, 1=On, 2=na | 2100 |
| uptime | sec | 2113 |
| MG1Torque |  | 2114 |
| MG2Torque |  | 2115 |
| MG1Raw |  | 2116 |
| MG2Raw |  | 2117 |
| MG1Raw2 |  | 2118 |
| DMA_RxComplete | 0=Off, 1=On, 2=na | 2119 |
| DMA_TxComplete | 0=Off, 1=On, 2=na | 2120 |
| DMA_RxTimeout |  | 2121 |
| DMA_ConsecFail |  | 2122 |
| HTM_State |  | 2123 |
| maintainWakeups |  | 2124 |
| minsUntilAllowedAgain | Mins | 2125 |
