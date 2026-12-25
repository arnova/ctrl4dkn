#include "DaikinCtrl.h"
#include "util.h"
#include "EepromSettings.h"
#include "EepromLayout.h"
#include "MqttTopics.h"

CDaikinCtrl::CDaikinCtrl(CNetwork& network) : m_network(network)
{
  m_roomTempRollingAverager.SetAvgCount(PRIMARY_ZONE_ROOM_TEMP_AVG_TIME);
}


void CDaikinCtrl::LoadSettings()
{
  CEepromSettings::Load(EEPROM_MQTT_INTERVAL, m_iMqttUpdateInterval, MQTT_UPDATE_TIME_MIN, MQTT_UPDATE_TIME_MAX, MQTT_UPDATE_TIME_DEFAULT);

  // NOTE: 0 = disabled is also allowed (below min)
  CEepromSettings::Load(EEPROM_NET_WD_TIMEOUT, m_iNetWatchDogTimeout, 0, NETWORK_WATCHDOG_TIMEOUT_MAX, NETWORK_WATCHDOG_TIMEOUT_DEFAULT);
  if (m_iNetWatchDogTimeout != 0 && m_iNetWatchDogTimeout < NETWORK_WATCHDOG_TIMEOUT_MIN)
  {
    m_iNetWatchDogTimeout = NETWORK_WATCHDOG_TIMEOUT_DEFAULT;
  }

  CEepromSettings::Load(EEPROM_NET_WD_RECOVER, m_iNetWatchDogRecovery, NETWORK_WATCHDOG_RECOVERY_MIN, NETWORK_WATCHDOG_RECOVERY_MAX, NETWORK_WATCHDOG_RECOVERY_DEFAULT);

  CEepromSettings::Load(EEPROM_LOW_TEMP_SEC_ZONE, m_bLowTemperatureSecondaryZone, LOW_TEMP_SECONDARY_ZONE_DEFAULT);
  CEepromSettings::Load(EEPROM_SC_PREVENTION, m_bShortCyclePrevention, SHORT_CYCLE_PREVENTION_DEFAULT);

  // Expert settings
  // NOTE: 0 = disabled is also allowed (below min)
  CEepromSettings::Load(EEPROM_LWT_MAX, m_fLeavingWaterMax, 0.0f, LEAVING_WATER_MAX_MAX, LEAVING_WATER_MAX_DEFAULT);
  if (m_fLeavingWaterMax != 0.0f && m_fLeavingWaterMax < LEAVING_WATER_MAX_MIN)
  {
    m_fLeavingWaterMax = LEAVING_WATER_MAX_DEFAULT;
  }

  CEepromSettings::Load(EEPROM_VALVE_DELAY, m_iPrimaryZoneValveDelay, PRIMARY_ZONE_VALVE_DELAY_MIN, PRIMARY_ZONE_VALVE_DELAY_MAX, PRIMARY_ZONE_VALVE_DELAY_DEFAULT);
  CEepromSettings::Load(EEPROM_FLOOR_DELAY, m_iFloorProtectionDelay, FLOOR_PROTECTION_DELAY_MIN, FLOOR_PROTECTION_DELAY_MAX, FLOOR_PROTECTION_DELAY_DEFAULT);
  CEepromSettings::Load(EEPROM_LWT_COOL_DOWN, m_iLwtCoolDownDelay, LWT_COOL_DOWN_DELAY_TIME_MIN, LWT_COOL_DOWN_DELAY_TIME_MAX, LWT_COOL_DOWN_DELAY_TIME_DEFAULT);

  CEepromSettings::Load(EEPROM_SC_SMALL_WINDOW, m_iShortCycleSmallWindow, SHORT_CYCLE_SMALL_WINDOW_MIN, SHORT_CYCLE_SMALL_WINDOW_MAX, SHORT_CYCLE_SMALL_WINDOW_DEFAULT);
  CEepromSettings::Load(EEPROM_SC_SMALL_COUNT, m_iShortCycleSmallWindowCount, SHORT_CYCLE_SMALL_WINDOW_COUNT_MIN, SHORT_CYCLE_SMALL_WINDOW_COUNT_MAX, SHORT_CYCLE_SMALL_WINDOW_COUNT_DEFAULT);
  CEepromSettings::Load(EEPROM_SC_LARGE_WINDOW, m_iShortCycleLargeWindow, SHORT_CYCLE_LARGE_WINDOW_MIN, SHORT_CYCLE_LARGE_WINDOW_MAX, SHORT_CYCLE_LARGE_WINDOW_DEFAULT);
  CEepromSettings::Load(EEPROM_SC_LARGE_COUNT, m_iShortCycleLargeWindowCount, SHORT_CYCLE_LARGE_WINDOW_COUNT_MIN, SHORT_CYCLE_LARGE_WINDOW_COUNT_MAX, SHORT_CYCLE_LARGE_WINDOW_COUNT_DEFAULT);
  CEepromSettings::Load(EEPROM_SC_RECOVERY, m_iShortCycleRecoveryTime, SHORT_CYCLE_RECOVERY_TIME_MIN, SHORT_CYCLE_RECOVERY_TIME_MAX, SHORT_CYCLE_RECOVERY_TIME_DEFAULT);

  ApplyShortCycleConfig();

  CEepromSettings::Load(EEPROM_ZONE_SEC_MIN_OFF, m_iZoneSecMinOffTime, ZONE_SEC_MIN_OFF_TIME_MIN, ZONE_SEC_MIN_OFF_TIME_MAX, ZONE_SEC_MIN_OFF_TIME_DEFAULT);
  CEepromSettings::Load(EEPROM_ZONE_SEC_MIN_ON, m_iZoneSecMinOnTime, ZONE_SEC_MIN_ON_TIME_MIN, ZONE_SEC_MIN_ON_TIME_MAX, ZONE_SEC_MIN_ON_TIME_DEFAULT);
  CEepromSettings::Load(EEPROM_ZONE_SEC_COMP_START, m_iZoneSecCompStartTime, ZONE_SEC_COMP_START_TIME_MIN, ZONE_SEC_COMP_START_TIME_MAX, ZONE_SEC_COMP_START_TIME_DEFAULT);

  m_bPublishSettings = true;
}


void CDaikinCtrl::Reset()
{
  m_iNetworkWatchdogCounter = 0;
  m_iNetworkWatchdogRecoveryCounter = 0;

  m_bPublishSettings = true;

  // Clear short cycle history (also ends any active short cycle recovery)
  m_shortCyclePrimary.Reset();
  m_shortCycleSecondary.Reset();

  m_roomTempRollingAverager.Reset();

  // Restart the secondary zone switching state machine (disables the secondary zone first)
  m_iSecState = SEC_STATE_IDLE;

  LoadSettings();
}


void CDaikinCtrl::FactoryReset()
{
  // Erase all controller settings (network settings are stored before these). LoadSettings() then falls back to defaults
  CEepromSettings::Erase(EEPROM_CTRL_START, EEPROM_MAX_SIZE - EEPROM_CTRL_START);

  // Reset controller (also reloads settings)
  Reset();
}


void CDaikinCtrl::MqttPublishDiscovery()
{
  CMqttClient& mqttClient = m_network.GetMqttClient();

  // Publish MQTT config for eg. HA discovery and subscribe to control topics
  mqttClient.PublishSwitchConfig(MQTT_CONTROLLER_ON_OFF);
  mqttClient.PublishSwitchConfig(MQTT_ZONE_PRIMARY_ENABLE);

  // Secondary zone enable used to be a switch: Remove its (retained) config, so HA drops the stale switch entity.
  // NOTE: Must be done before publishing the select config, as unpublishing also unsubscribes the (same) setter topic
  mqttClient.UnpublishSwitchConfig(MQTT_ZONE_SECONDARY_ENABLE);
  static const char* const SEC_ENABLE_OPTIONS[] = { "on", "off", "hold" };
  mqttClient.PublishSelectConfig(MQTT_ZONE_SECONDARY_ENABLE, SEC_ENABLE_OPTIONS, 3);

  mqttClient.PublishSwitchConfig(MQTT_ZONE_SECONDARY_FORCE);
  mqttClient.PublishSwitchConfig(MQTT_VALVE_PRIMARY_CLOSE_FORCE);
  mqttClient.PublishSwitchConfig(MQTT_DAIKIN_DISABLE);

#ifdef DAIKIN_PREFERENTIAL_RELAY
  mqttClient.PublishSwitchConfig(MQTT_GAS_ONLY);
#endif

#ifdef ROOM1_VALVE_RELAY
  mqttClient.PublishSwitchConfig(MQTT_ROOM1_ENABLE);
  mqttClient.PublishBinarySensorConfig(MQTT_VALVE_ROOM1_OPEN);
#endif
#ifdef ROOM2_VALVE_RELAY
  mqttClient.PublishSwitchConfig(MQTT_ROOM2_ENABLE);
  mqttClient.PublishBinarySensorConfig(MQTT_VALVE_ROOM2_OPEN);
#endif
#ifdef ROOM3_VALVE_RELAY
  mqttClient.PublishSwitchConfig(MQTT_ROOM3_ENABLE);
  mqttClient.PublishBinarySensorConfig(MQTT_VALVE_ROOM3_OPEN);
#endif
#ifdef ROOM4_VALVE_RELAY
  mqttClient.PublishSwitchConfig(MQTT_ROOM4_ENABLE);
  mqttClient.PublishBinarySensorConfig(MQTT_VALVE_ROOM4_OPEN);
#endif
  mqttClient.PublishBinarySensorConfig(MQTT_VALVE_ZONE_PRIMARY_OPEN);
  mqttClient.PublishBinarySensorConfig(MQTT_DAIKIN_PRIMARY_ENABLED);
  mqttClient.PublishBinarySensorConfig(MQTT_DAIKIN_SECONDARY_ENABLED);
  mqttClient.PublishBinarySensorConfig(MQTT_ZONE_SECONDARY_ALLOWED);
  mqttClient.PublishBinarySensorConfig(MQTT_LEAVING_WATER_TOO_HIGH);
  mqttClient.PublishBinarySensorConfig(MQTT_SHORT_CYCLE_PRIMARY_DETECTED);
  mqttClient.PublishBinarySensorConfig(MQTT_SHORT_CYCLE_SECONDARY_DETECTED);

  mqttClient.PublishSensorConfig(MQTT_AVG_ROOM_TEMPERATURE, "°C", "temperature", "measurement");

  // Network diagnostics (values are published by CNetwork)
  mqttClient.PublishSensorConfig(MQTT_WIFI_SSID, "", "", "", true);
  mqttClient.PublishSensorConfig(MQTT_WIFI_RSSI, "dBm", "signal_strength", "measurement", true);
  mqttClient.PublishSensorConfig(MQTT_WIFI_CHANNEL, "", "", "", true);
  mqttClient.PublishSensorConfig(MQTT_WIFI_CONN_TIME, "", "", "", true);
  mqttClient.PublishSensorConfig(MQTT_MAC_ADDRESS, "", "", "", true);
  mqttClient.PublishSensorConfig(MQTT_IP_ADDRESS, "", "", "", true);
  mqttClient.PublishSensorConfig(MQTT_IP_NETMASK, "", "", "", true);

  mqttClient.PublishSensorConfig(MQTT_UPDATE_INTERVAL, "s", "", "", true);
  mqttClient.PublishSensorConfig(MQTT_NET_WD_TIMEOUT, "s", "", "", true);
  mqttClient.PublishSensorConfig(MQTT_NET_WD_RECOVERY, "s", "", "", true);
  mqttClient.PublishBinarySensorConfig(MQTT_SHORT_CYCLE_PREVENT, true);
  mqttClient.PublishBinarySensorConfig(MQTT_LOW_TEMPERATURE_SECONDARY_ZONE, true);
  mqttClient.PublishSensorConfig(MQTT_UP_TIME, "", "", "", true);

  mqttClient.PublishSensorConfig(MQTT_LWT_MAX, "°C", "temperature", "", true);
  mqttClient.PublishSensorConfig(MQTT_FLOOR_PROTECTION_DELAY, "s", "", "", true);
  mqttClient.PublishSensorConfig(MQTT_PRIMARY_ZONE_VALVE_DELAY, "s", "", "", true);
  mqttClient.PublishSensorConfig(MQTT_LWT_COOL_DOWN_DELAY, "s", "", "", true);
  mqttClient.PublishSensorConfig(MQTT_SC_SMALL_WINDOW, "min", "", "", true);
  mqttClient.PublishSensorConfig(MQTT_SC_SMALL_WINDOW_COUNT, "", "", "", true);
  mqttClient.PublishSensorConfig(MQTT_SC_LARGE_WINDOW, "min", "", "", true);
  mqttClient.PublishSensorConfig(MQTT_SC_LARGE_WINDOW_COUNT, "", "", "", true);
  mqttClient.PublishSensorConfig(MQTT_SC_RECOVERY_TIME, "min", "", "", true);
  mqttClient.PublishSensorConfig(MQTT_ZONE_SEC_MIN_OFF_TIME, "min", "", "", true);
  mqttClient.PublishSensorConfig(MQTT_ZONE_SEC_MIN_ON_TIME, "min", "", "", true);
  mqttClient.PublishSensorConfig(MQTT_ZONE_SEC_COMP_START_TIME, "min", "", "", true);
}


void CDaikinCtrl::MqttP1P2Subscribe()
{
  CMqttClient& mqttClient = m_network.GetMqttClient();

  // Subscribe to messages from p1p2serial etc.
  mqttClient.subscribe(MQTT_P1P2_P_DATE_TIME, 1); // For watchdog
  mqttClient.subscribe(MQTT_P1P2_P_ALTHERMA_ON, 1);
  mqttClient.subscribe(MQTT_P1P2_P_PRIMARY_ZONE_ROOM_TEMPERATURE, 1);
  mqttClient.subscribe(MQTT_P1P2_P_PRIMARY_ZONE_TARGET_TEMPERATURE, 1);
  mqttClient.subscribe(MQTT_P1P2_P_LEAVING_WATER_TEMP, 1);
  mqttClient.subscribe(MQTT_P1P2_P_VALVE_ZONE_MAIN, 1);
  mqttClient.subscribe(MQTT_P1P2_P_DEFROST_ACTIVE, 1);
  mqttClient.subscribe(MQTT_P1P2_P_COMPRESSOR, 1);
  mqttClient.subscribe(MQTT_P1P2_P_CIRCULATION_PUMP_ON, 1);
  mqttClient.subscribe(MQTT_P1P2_P_HEATING_ON, 1);
  mqttClient.subscribe(MQTT_P1P2_P_COOLING_ON, 1);
}


void CDaikinCtrl::MqttOnConnect()
{
  MqttPublishDiscovery();
  MqttP1P2Subscribe();
}


void CDaikinCtrl::MqttPublishBool(const char* strTopic, bool& bPublish, const bool bVal)
{
  // Publish when changed (or republish requested)
  if (bPublish || m_bMqttRepublish)
  {
    bPublish = false;
    m_network.GetMqttClient().PublishBool(strTopic, bVal);
  }
}


bool CDaikinCtrl::MqttPublishValues()
{
  if (!m_network.IsMqttConnected())
    return false;

  char strBuf[24]; // Enough room for signed/unsigned 32 bit number or our floats with 4 digit precision

  CMqttClient& mqttClient = m_network.GetMqttClient();

  // Publish our f/w version. Note: Static so only published on request
  if (m_bMqttRepublish)
  {
    mqttClient.PublishMessage(MQTT_FW_VERSION, MY_VERSION);
  }

  if (m_bPublishSettings || m_bMqttRepublish)
  {
    m_bPublishSettings = false;

    mqttClient.PublishUInt(MQTT_UPDATE_INTERVAL, m_iMqttUpdateInterval);
    mqttClient.PublishUInt(MQTT_NET_WD_TIMEOUT, m_iNetWatchDogTimeout);
    mqttClient.PublishUInt(MQTT_NET_WD_RECOVERY, m_iNetWatchDogRecovery);
    mqttClient.PublishBool(MQTT_SHORT_CYCLE_PREVENT, m_bShortCyclePrevention);
    mqttClient.PublishBool(MQTT_LOW_TEMPERATURE_SECONDARY_ZONE, m_bLowTemperatureSecondaryZone);

    if (m_fLeavingWaterMax == 0.0f)
    {
      mqttClient.PublishMessage(MQTT_LWT_MAX, "None"); // Disabled: Home Assistant: state "unknown"
    }
    else
    {
      mqttClient.PublishFloat(MQTT_LWT_MAX, m_fLeavingWaterMax, 1);
    }

    mqttClient.PublishUInt(MQTT_FLOOR_PROTECTION_DELAY, m_iFloorProtectionDelay);
    mqttClient.PublishUInt(MQTT_PRIMARY_ZONE_VALVE_DELAY, m_iPrimaryZoneValveDelay);
    mqttClient.PublishUInt(MQTT_LWT_COOL_DOWN_DELAY, m_iLwtCoolDownDelay);
    mqttClient.PublishUInt(MQTT_SC_SMALL_WINDOW, m_iShortCycleSmallWindow);
    mqttClient.PublishUInt(MQTT_SC_SMALL_WINDOW_COUNT, m_iShortCycleSmallWindowCount);
    mqttClient.PublishUInt(MQTT_SC_LARGE_WINDOW, m_iShortCycleLargeWindow);
    mqttClient.PublishUInt(MQTT_SC_LARGE_WINDOW_COUNT, m_iShortCycleLargeWindowCount);
    mqttClient.PublishUInt(MQTT_SC_RECOVERY_TIME, m_iShortCycleRecoveryTime);
    mqttClient.PublishUInt(MQTT_ZONE_SEC_MIN_OFF_TIME, m_iZoneSecMinOffTime);
    mqttClient.PublishUInt(MQTT_ZONE_SEC_MIN_ON_TIME, m_iZoneSecMinOnTime);
    mqttClient.PublishUInt(MQTT_ZONE_SEC_COMP_START_TIME, m_iZoneSecCompStartTime);
  }

  // Publish these MQTT values (if any) when timer expires (and connected)
  if (m_mqttPublishTimer > m_iMqttUpdateInterval * 1000 || m_bMqttRepublish)
  {
    m_mqttPublishTimer = 0;

    MqttPublishBool(MQTT_CONTROLLER_ON_OFF, m_bPublishCtrlEnable, m_bCtrlEnable);
    MqttPublishBool(MQTT_ZONE_PRIMARY_ENABLE, m_bPublishCtrlZonePriEnable, m_bCtrlZonePriEnable);

    if (m_bPublishCtrlZoneSecEnable || m_bMqttRepublish)
    {
      m_bPublishCtrlZoneSecEnable = false;
      mqttClient.PublishMessage(MQTT_ZONE_SECONDARY_ENABLE, m_bCtrlZoneSecEnableOn ? "on" : (m_bCtrlZoneSecEnableOff ? "off" : "hold"));
    }

    MqttPublishBool(MQTT_ZONE_SECONDARY_FORCE, m_bPublishCtrlZoneSecForce, m_bCtrlZoneSecForce);
    MqttPublishBool(MQTT_VALVE_PRIMARY_CLOSE_FORCE, m_bPublishCtrlValvePriCloseForce, m_bCtrlValvePriCloseForce);
    MqttPublishBool(MQTT_DAIKIN_DISABLE, m_bPublishCtrlDaikinDisable, m_bCtrlDaikinDisable);

#ifdef DAIKIN_PREFERENTIAL_RELAY
    MqttPublishBool(MQTT_GAS_ONLY, m_bPublishCtrlGasOnly, m_bCtrlGasOnly);
#endif
#ifdef ROOM1_VALVE_RELAY
    MqttPublishBool(MQTT_ROOM1_ENABLE, m_bPublishCtrlRoom1Enable, m_bCtrlRoom1Enable);
    MqttPublishBool(MQTT_VALVE_ROOM1_OPEN, m_bPublishRoom1ValveOpen, m_bRoom1ValveOpen);
#endif
#ifdef ROOM2_VALVE_RELAY
    MqttPublishBool(MQTT_ROOM2_ENABLE, m_bPublishCtrlRoom2Enable, m_bCtrlRoom2Enable);
    MqttPublishBool(MQTT_VALVE_ROOM2_OPEN, m_bPublishRoom2ValveOpen, m_bRoom2ValveOpen);
#endif
#ifdef ROOM3_VALVE_RELAY
    MqttPublishBool(MQTT_ROOM3_ENABLE, m_bPublishCtrlRoom3Enable, m_bCtrlRoom3Enable);
    MqttPublishBool(MQTT_VALVE_ROOM3_OPEN, m_bPublishRoom3ValveOpen, m_bRoom3ValveOpen);
#endif
#ifdef ROOM4_VALVE_RELAY
    MqttPublishBool(MQTT_ROOM4_ENABLE, m_bPublishCtrlRoom4Enable, m_bCtrlRoom4Enable);
    MqttPublishBool(MQTT_VALVE_ROOM4_OPEN, m_bPublishRoom4ValveOpen, m_bRoom4ValveOpen);
#endif

    MqttPublishBool(MQTT_LEAVING_WATER_TOO_HIGH, m_bPublishLeavingWaterTooHigh, m_bLeavingWaterTooHigh);
    MqttPublishBool(MQTT_VALVE_ZONE_PRIMARY_OPEN, m_bPublishValveZonePrimaryOpen, m_bValveZonePrimaryOpen);
    MqttPublishBool(MQTT_DAIKIN_PRIMARY_ENABLED, m_bPublishDaikinZonePrimaryEnable, m_bDaikinZonePrimaryEnable);
    MqttPublishBool(MQTT_DAIKIN_SECONDARY_ENABLED, m_bPublishDaikinZoneSecondaryEnable, m_bDaikinZoneSecondaryEnable);
    MqttPublishBool(MQTT_ZONE_SECONDARY_ALLOWED, m_bPublishZoneSecEnable, m_bZoneSecEnable);

    if (m_bPublishAveragePrimaryZoneRoomTemp || m_bMqttRepublish)
    {
      m_bPublishAveragePrimaryZoneRoomTemp = false;
      // No value (yet): Home Assistant: state "unknown"
      mqttClient.PublishMessage(MQTT_AVG_ROOM_TEMPERATURE, (strlen(m_strAveragePrimaryZoneRoomTemp) == 0) ? "None" : m_strAveragePrimaryZoneRoomTemp);
    }

    MqttPublishBool(MQTT_SHORT_CYCLE_PRIMARY_DETECTED, m_bPublishZonePrimaryShortCycleDetected, m_bZonePrimaryShortCycleDetected);
    MqttPublishBool(MQTT_SHORT_CYCLE_SECONDARY_DETECTED, m_bPublishZoneSecondaryShortCycleDetected, m_bZoneSecondaryShortCycleDetected);

    // Publish uptime. Note: Always published since it changes every interval
    const CUptime::uptime_t upTime = GetUpTime();
    snprintf(strBuf, sizeof(strBuf), "%ud %02u:%02u:%02u", upTime.iDays, upTime.iHours, upTime.iMinutes, upTime.iSeconds);
    mqttClient.PublishMessage(MQTT_UP_TIME, strBuf);

    // Publish time since the last WiFi (re)connect. Note: Always published since it changes every interval
    const CUptime::uptime_t wifiConnTime = m_network.GetWifiConnTime();
    snprintf(strBuf, sizeof(strBuf), "%ud %02u:%02u:%02u", wifiConnTime.iDays, wifiConnTime.iHours, wifiConnTime.iMinutes, wifiConnTime.iSeconds);
    mqttClient.PublishMessage(MQTT_WIFI_CONN_TIME, strBuf);

    // Publish WiFi signal strength. Note: Always published since it fluctuates continuously
    mqttClient.PublishInt(MQTT_WIFI_RSSI, WiFi.RSSI());
  }

  m_bMqttRepublish = false;

  return true;
}


void CDaikinCtrl::SetMqttUpdateInterval(const uint8_t iInterval)
{
  if (CEepromSettings::Store(EEPROM_MQTT_INTERVAL, m_iMqttUpdateInterval, iInterval))
  {
    m_bPublishSettings = true;
  }
}


void CDaikinCtrl::SetNetWatchDogTimeout(const uint16_t iTime)
{
  if (CEepromSettings::Store(EEPROM_NET_WD_TIMEOUT, m_iNetWatchDogTimeout, iTime))
  {
    m_bPublishSettings = true;
  }
}


void CDaikinCtrl::SetNetWatchDogRecovery(const uint16_t iTime)
{
  if (CEepromSettings::Store(EEPROM_NET_WD_RECOVER, m_iNetWatchDogRecovery, iTime))
  {
    m_bPublishSettings = true;
  }
}


void CDaikinCtrl::SetLowTemperatureSecondaryZone(const bool bVal)
{
  if (CEepromSettings::Store(EEPROM_LOW_TEMP_SEC_ZONE, m_bLowTemperatureSecondaryZone, bVal))
  {
    m_bPublishSettings = true;
  }
}


void CDaikinCtrl::SetShortCyclePrevention(const bool bVal)
{
  if (CEepromSettings::Store(EEPROM_SC_PREVENTION, m_bShortCyclePrevention, bVal))
  {
    m_bPublishSettings = true;
  }
}


void CDaikinCtrl::SetLeavingWaterMax(const float fVal)
{
  if (CEepromSettings::Store(EEPROM_LWT_MAX, m_fLeavingWaterMax, fVal))
  {
    m_bPublishSettings = true;
  }
}


void CDaikinCtrl::SetPrimaryZoneValveDelay(const uint16_t iTime)
{
  if (CEepromSettings::Store(EEPROM_VALVE_DELAY, m_iPrimaryZoneValveDelay, iTime))
  {
    m_bPublishSettings = true;
  }
}


void CDaikinCtrl::SetFloorProtectionDelay(const uint16_t iTime)
{
  if (CEepromSettings::Store(EEPROM_FLOOR_DELAY, m_iFloorProtectionDelay, iTime))
  {
    m_bPublishSettings = true;
  }
}


void CDaikinCtrl::SetLwtCoolDownDelay(const uint16_t iTime)
{
  if (CEepromSettings::Store(EEPROM_LWT_COOL_DOWN, m_iLwtCoolDownDelay, iTime))
  {
    m_bPublishSettings = true;
  }
}


void CDaikinCtrl::ApplyShortCycleConfig()
{
  m_shortCyclePrimary.SetConfig(m_iShortCycleSmallWindow, m_iShortCycleSmallWindowCount, m_iShortCycleLargeWindow, m_iShortCycleLargeWindowCount, m_iShortCycleRecoveryTime);
  m_shortCycleSecondary.SetConfig(m_iShortCycleSmallWindow, m_iShortCycleSmallWindowCount, m_iShortCycleLargeWindow, m_iShortCycleLargeWindowCount, m_iShortCycleRecoveryTime);
}


void CDaikinCtrl::SetShortCycleSmallWindow(const uint16_t iTime)
{
  if (CEepromSettings::Store(EEPROM_SC_SMALL_WINDOW, m_iShortCycleSmallWindow, iTime))
  {
    ApplyShortCycleConfig();
    m_bPublishSettings = true;
  }
}


void CDaikinCtrl::SetShortCycleSmallWindowCount(const uint8_t iCount)
{
  if (CEepromSettings::Store(EEPROM_SC_SMALL_COUNT, m_iShortCycleSmallWindowCount, iCount))
  {
    ApplyShortCycleConfig();
    m_bPublishSettings = true;
  }
}


void CDaikinCtrl::SetShortCycleLargeWindow(const uint16_t iTime)
{
  if (CEepromSettings::Store(EEPROM_SC_LARGE_WINDOW, m_iShortCycleLargeWindow, iTime))
  {
    ApplyShortCycleConfig();
    m_bPublishSettings = true;
  }
}


void CDaikinCtrl::SetShortCycleLargeWindowCount(const uint8_t iCount)
{
  if (CEepromSettings::Store(EEPROM_SC_LARGE_COUNT, m_iShortCycleLargeWindowCount, iCount))
  {
    ApplyShortCycleConfig();
    m_bPublishSettings = true;
  }
}


void CDaikinCtrl::SetShortCycleRecoveryTime(const uint16_t iTime)
{
  if (CEepromSettings::Store(EEPROM_SC_RECOVERY, m_iShortCycleRecoveryTime, iTime))
  {
    ApplyShortCycleConfig();
    m_bPublishSettings = true;
  }
}


void CDaikinCtrl::SetZoneSecMinOffTime(const uint16_t iTime)
{
  if (CEepromSettings::Store(EEPROM_ZONE_SEC_MIN_OFF, m_iZoneSecMinOffTime, iTime))
  {
    m_bPublishSettings = true;
  }
}


void CDaikinCtrl::SetZoneSecMinOnTime(const uint16_t iTime)
{
  if (CEepromSettings::Store(EEPROM_ZONE_SEC_MIN_ON, m_iZoneSecMinOnTime, iTime))
  {
    m_bPublishSettings = true;
  }
}


void CDaikinCtrl::SetZoneSecCompStartTime(const uint16_t iTime)
{
  if (CEepromSettings::Store(EEPROM_ZONE_SEC_COMP_START, m_iZoneSecCompStartTime, iTime))
  {
    m_bPublishSettings = true;
  }
}


void CDaikinCtrl::UpdateLeavingWaterTooHigh(const bool bVal)
{
  if (m_bLeavingWaterTooHigh != bVal)
  {
    m_bLeavingWaterTooHigh = bVal;
    m_bPublishLeavingWaterTooHigh = true;
  }
}


// Write valve relay, taking its polarity into account (1 = normally closed, 0 = normally open)
static void WriteValveRelay(const uint8_t iPin, const bool bPolarity, const bool bOpen)
{
  digitalWrite(iPin, (bOpen == bPolarity) ? HIGH : LOW);
}


void CDaikinCtrl::UpdateValveZonePrimaryOpen(const bool bVal)
{
  WriteValveRelay(PRIMARY_ZONE_VALVE_RELAY, PRIMARY_ZONE_VALVE_POLARITY, bVal);

  if (m_bValveZonePrimaryOpen != bVal)
  {
    m_bValveZonePrimaryOpen = bVal;
    m_bPublishValveZonePrimaryOpen = true;
  }
}


void CDaikinCtrl::UpdateRoom1ValveOpen(const bool bVal)
{
#ifdef ROOM1_VALVE_RELAY
  WriteValveRelay(ROOM1_VALVE_RELAY, ROOM1_VALVE_POLARITY, bVal);

  if (m_bRoom1ValveOpen != bVal)
  {
    m_bRoom1ValveOpen = bVal;
    m_bPublishRoom1ValveOpen = true;
  }
#endif
}


void CDaikinCtrl::UpdateRoom2ValveOpen(const bool bVal)
{
#ifdef ROOM2_VALVE_RELAY
  WriteValveRelay(ROOM2_VALVE_RELAY, ROOM2_VALVE_POLARITY, bVal);

  if (m_bRoom2ValveOpen != bVal)
  {
    m_bRoom2ValveOpen = bVal;
    m_bPublishRoom2ValveOpen = true;
  }
#endif
}


void CDaikinCtrl::UpdateRoom3ValveOpen(const bool bVal)
{
#ifdef ROOM3_VALVE_RELAY
  WriteValveRelay(ROOM3_VALVE_RELAY, ROOM3_VALVE_POLARITY, bVal);

  if (m_bRoom3ValveOpen != bVal)
  {
    m_bRoom3ValveOpen = bVal;
    m_bPublishRoom3ValveOpen = true;
  }
#endif
}


void CDaikinCtrl::UpdateRoom4ValveOpen(const bool bVal)
{
#ifdef ROOM4_VALVE_RELAY
  WriteValveRelay(ROOM4_VALVE_RELAY, ROOM4_VALVE_POLARITY, bVal);

  if (m_bRoom4ValveOpen != bVal)
  {
    m_bRoom4ValveOpen = bVal;
    m_bPublishRoom4ValveOpen = true;
  }
#endif
}


void CDaikinCtrl::UpdateDaikinZonePrimaryEnable(const bool bVal)
{
#ifdef DAIKIN_PRIMARY_ZONE_RELAY
  digitalWrite(DAIKIN_PRIMARY_ZONE_RELAY, bVal ? HIGH : LOW);

  if (m_bDaikinZonePrimaryEnable != bVal)
  {
    m_bDaikinZonePrimaryEnable = bVal;
    m_bPublishDaikinZonePrimaryEnable = true;
  }
#endif
}


void CDaikinCtrl::UpdateDaikinZoneSecondaryEnable(const bool bVal)
{
#ifdef DAIKIN_SECONDARY_ZONE_RELAY
  digitalWrite(DAIKIN_SECONDARY_ZONE_RELAY, bVal ? HIGH : LOW);

  if (m_bDaikinZoneSecondaryEnable != bVal)
  {
    m_bDaikinZoneSecondaryEnable = bVal;
    m_bPublishDaikinZoneSecondaryEnable = true;
  }
#endif
}


void CDaikinCtrl::UpdateAveragePrimaryZoneRoomTemp(const float fVal)
{
  char strTemperature[sizeof(m_strAveragePrimaryZoneRoomTemp)];
  snprintf(strTemperature, sizeof(strTemperature), "%.1f", fVal);

  if (!STRIEQUALS(strTemperature, m_strAveragePrimaryZoneRoomTemp))
  {
    strcpy(m_strAveragePrimaryZoneRoomTemp, strTemperature);
    m_bPublishAveragePrimaryZoneRoomTemp = true;
  }
}


void CDaikinCtrl::UpdateZonePrimaryShortCycleDetected(const bool bVal)
{
  if (m_bZonePrimaryShortCycleDetected != bVal)
  {
    m_bZonePrimaryShortCycleDetected = bVal;
    m_bPublishZonePrimaryShortCycleDetected = true;
  }
}


void CDaikinCtrl::UpdateZoneSecondaryShortCycleDetected(const bool bVal)
{
  if (m_bZoneSecondaryShortCycleDetected != bVal)
  {
    m_bZoneSecondaryShortCycleDetected = bVal;
    m_bPublishZoneSecondaryShortCycleDetected = true;
  }
}


void CDaikinCtrl::ShortCycleHandling()
{
  const bool bHeatpumpOn = m_bP1P2CompressorOn || m_bP1P2DefrostActive;

  if (!m_bAlthermaOn)
  {
    m_shortCyclePrimary.Reset();
    m_shortCycleSecondary.Reset();
  }
  else
  {
    m_shortCycleSecondary.Loop(bHeatpumpOn && m_bDaikinSecondaryZoneOn);
    m_shortCyclePrimary.Loop(bHeatpumpOn && !m_bDaikinSecondaryZoneOn); // When on, assume primary is active
  }

  // Publish to mqtt
  UpdateZonePrimaryShortCycleDetected(m_shortCyclePrimary.IsRecoveryActive());
  UpdateZoneSecondaryShortCycleDetected(m_shortCycleSecondary.IsRecoveryActive());
}


void CDaikinCtrl::CheckNetworkWatchDog()
{
  // Handle watchdog (timeout 0 = disabled)
  if (m_iNetWatchDogTimeout == 0)
  {
    m_iNetworkWatchdogCounter = 0;
    m_iNetworkWatchdogRecoveryCounter = 0;
  }
  else if (m_iNetworkWatchdogCounter < m_iNetWatchDogTimeout)
  {
    m_iNetworkWatchdogCounter++;
    if (m_iNetworkWatchdogRecoveryCounter > 0)
    {
      m_iNetworkWatchdogRecoveryCounter--;
    }
  }
  else
  {
    m_iNetworkWatchdogRecoveryCounter = m_iNetWatchDogRecovery;
  }
}


void CDaikinCtrl::SetZoneSecEnable(const bool bVal)
{
  if (m_bZoneSecEnable != bVal)
  {
    m_bZoneSecEnable = bVal;
    m_bPublishZoneSecEnable = true;
  }
}


// Secondary zone may be switched off: compressor off, Daikin secondary relay off, or both on for the min. on time
// (switching back to primary always stops the compressor due to leaving water overshoot)
bool CDaikinCtrl::IsZoneSecOffAllowed() const
{
  const uint32_t iMinOnTimeMs = (uint32_t) m_iZoneSecMinOnTime * 60000UL;
  return !m_bP1P2CompressorOn || !m_bDaikinZoneSecondaryEnable ||
         (m_DaikinSecOnTimer > iMinOnTimeMs && m_CompOnTimer > iMinOnTimeMs);
}


void CDaikinCtrl::UpdateSecondaryEnable()
{
  // NOTE: For the compressor on/off timers, an active defrost also counts as compressor on
  const bool bCompressorOn = m_bP1P2CompressorOn || m_bP1P2DefrostActive;

  if (bCompressorOn)
  {
    m_CompOffTimer = 0;
  }
  else
  {
    m_CompOnTimer = 0;
  }

  // NOTE: Use the actual Daikin secondary zone relay state (eg. off when Daikin is disabled or during floor protection)
  if (m_bDaikinZoneSecondaryEnable)
  {
    m_DaikinSecOffTimer = 0;
  }
  else
  {
    m_DaikinSecOnTimer = 0;
  }

  switch (m_iSecState)
  {
    case SEC_STATE_IDLE:
    {
      SetZoneSecEnable(false);
      m_iSecState = SEC_STATE_WAIT_STATE;
    }
    break;

    // Wait for mqtt secondary zone enable on = true
    case SEC_STATE_WAIT_STATE:
    {
      if (m_bCtrlZoneSecEnableOn)
      {
        SetZoneSecEnable(true);
        m_iSecState = SEC_STATE_COMP_WAIT;
      }
    }
    break;

    // Wait for compressor to turn on
    case SEC_STATE_COMP_WAIT:
    {
      if (m_bP1P2CompressorOn)
      {
        m_iSecState = SEC_STATE_OFF_WAIT;
      }
      else if (m_bCtrlZoneSecEnableOff)
      {
        if (m_bDaikinZoneSecondaryEnable)
        {
          // Daikin secondary relay is on, so the compressor may be about to start: Give it the start time first
          m_iSecState = SEC_STATE_OFF_START_WAIT;
        }
        else
        {
          // No pending Daikin request: Switch off right away, but still apply the min. off time (the compressor may have run briefly)
          SetZoneSecEnable(false);
          m_iSecState = SEC_STATE_ON_LOCKOUT_WAIT;
        }
      }
    }
    break;

    case SEC_STATE_OFF_START_WAIT:
    {
      // Switched off while the Daikin secondary relay is on but the compressor hasn't started yet
      if (m_bCtrlZoneSecEnableOn)
      {
        // Switched on again: Back to waiting for the compressor
        m_iSecState = SEC_STATE_COMP_WAIT;
      }
      else if (bCompressorOn)
      {
        // Compressor started after all: Apply the min. on time before switching off
        m_iSecState = SEC_STATE_OFF_LOCKOUT_WAIT;
      }
      else if (!m_bDaikinZoneSecondaryEnable || m_DaikinSecOnTimer > (uint32_t) m_iZoneSecCompStartTime * 60000UL)
      {
        // Relay off (eg. primary zone took over) or compressor didn't start within the start time: Switch off
        SetZoneSecEnable(false);
        m_iSecState = SEC_STATE_ON_LOCKOUT_WAIT;
      }
    }
    break;

    case SEC_STATE_OFF_WAIT:
    {
      if (m_bCtrlZoneSecEnableOff)
      {
        m_iSecState = SEC_STATE_OFF_LOCKOUT_WAIT;
      }
    }
    break;

    case SEC_STATE_OFF_LOCKOUT_WAIT:
    {
      // May only turn off when either:
      // - the compressor is off (due to eg. overshoot or gas heating), or
      // - the Daikin secondary relay is off (eg. primary zone heating), so switching off doesn't cause a zone switch, or
      // - both the Daikin secondary relay and the compressor have been on long enough
      //   (switching back to primary always stops the compressor due to leaving water overshoot)
      if (m_bCtrlZoneSecEnableOn)
      {
        // Switched on again before we switched off: Keep secondary zone on
        m_iSecState = SEC_STATE_OFF_WAIT;
      }
      else if (IsZoneSecOffAllowed())
      {
        SetZoneSecEnable(false);
        m_iSecState = SEC_STATE_ON_LOCKOUT_WAIT;
      }
    }
    break;

    case SEC_STATE_ON_LOCKOUT_WAIT:
    {
      // When either compressor or Daikin secondary zone relay has been off long enough, allow secondary heating again
      const uint32_t iMinOffTimeMs = (uint32_t) m_iZoneSecMinOffTime * 60000UL;
      if (m_DaikinSecOffTimer > iMinOffTimeMs || m_CompOffTimer > iMinOffTimeMs)
      {
        m_iSecState = SEC_STATE_IDLE;
      }
    }
    break;
  }

  // Force switched off while secondary enable is on (or hold) and allowed: Keep the force effect until the min. on time etc. allow switching off
  m_bZoneSecForce = m_bCtrlZoneSecForce || (m_bZoneSecForce && m_bZoneSecEnable && !m_bCtrlZoneSecEnableOff && !IsZoneSecOffAllowed());
}


void CDaikinCtrl::Update()
{
  // Update if room valves need to open
  m_bRoom1ValveOpenRq = m_bCtrlRoom1Enable;
#ifdef ROOM1_ENABLE
  m_bRoom1ValveOpenRq |= !digitalRead(ROOM1_ENABLE);
#endif

  m_bRoom2ValveOpenRq = m_bCtrlRoom2Enable;
#ifdef ROOM2_ENABLE
  m_bRoom2ValveOpenRq |= !digitalRead(ROOM2_ENABLE);
#endif

  m_bRoom3ValveOpenRq = m_bCtrlRoom3Enable;
#ifdef ROOM3_ENABLE
  m_bRoom3ValveOpenRq |= !digitalRead(ROOM3_ENABLE);
#endif

  m_bRoom4ValveOpenRq = m_bCtrlRoom4Enable;
#ifdef ROOM4_ENABLE
  m_bRoom4ValveOpenRq |= !digitalRead(ROOM4_ENABLE);
#endif

  const bool bPrimaryZoneEnable = m_bCtrlZonePriEnable && !(m_bShortCyclePrevention && m_bZonePrimaryShortCycleDetected);

  bool bSecondaryZoneEnable = m_bZoneSecEnable && !(m_bShortCyclePrevention && m_bZoneSecondaryShortCycleDetected);

#ifdef SECONDARY_ZONE_ENABLE
  bSecondaryZoneEnable |= !digitalRead(SECONDARY_ZONE_ENABLE);
#endif

  if (m_fP1P2PrimaryZoneRoomTemp <= 0.0f)
    m_roomTempRollingAverager.RemoveValue();
  else
    m_roomTempRollingAverager.UpdateValue(m_fP1P2PrimaryZoneRoomTemp);

  if (m_roomTempRollingAverager.HasValue())
  {
    UpdateAveragePrimaryZoneRoomTemp(m_roomTempRollingAverager.GetValue());
  }

  CheckNetworkWatchDog();

  ShortCycleHandling();

  // When Daikin is switched on, we incorperate a startup time
  if (!m_bP1P2AlthermaOn)
  {
    m_iDaikinStartupCounter = 0;
    m_bAlthermaOn = false;
  }
  else
  {
    // Consider Daikin on after DAIKIN_STARTUP_TIME seconds
    if (m_iDaikinStartupCounter < DAIKIN_STARTUP_TIME)
    {
      m_iDaikinStartupCounter++;
      m_iDaikinActiveOffCounter = 0; // NOTE: Need to keep active-off counter reset
    }
    else
    {
      m_bAlthermaOn = true;
    }
  }

  if (m_bP1P2CirculationPumpOn)
  {
    m_iDaikinActiveOffCounter = 0;
    m_bDaikinActive = true;
  }
  else
  {
    // Consider Daikin inactive after DAIKIN_ACTIVE_OFF_TIME seconds
    if (m_iDaikinActiveOffCounter < DAIKIN_ACTIVE_OFF_TIME)
    {
      m_iDaikinActiveOffCounter++;
    }
    else
    {
      m_bDaikinActive = false;
    }
  }

  if (m_bP1P2CoolingOn)
  {
    m_bPrimaryZoneValveClose = m_bZoneSecForce || m_bCtrlValvePriCloseForce;// && bSecondaryZoneEnable;
    m_bDaikinPrimaryZoneOn = bPrimaryZoneEnable && !m_bPrimaryZoneValveClose;
    m_bDaikinSecondaryZoneOn = !m_bDaikinPrimaryZoneOn && bSecondaryZoneEnable;
    m_iState = STATE_IDLE;
    return; // Cooling: Bypass statemachine
  }

  if (!m_bP1P2HeatingOn)
  {
    m_bPrimaryZoneValveClose = false;
    m_bDaikinPrimaryZoneOn = false;
    m_bDaikinSecondaryZoneOn = false;
    m_iState = STATE_IDLE;
    return; // Not heating (or cooling): Bypass statemachine
  }

  switch (m_iState)
  {
    case STATE_IDLE:
    {
      m_iState = STATE_WAIT_STATE;
    }
    break;

    case STATE_WAIT_STATE:
    {
      // NOTE: Need to enable secondary zone as soon as the primary zone is at set-point (not + half hysteresis!).
      //       This is due to (possible) modulation else it may take forever before we switch over.
      //       Furthermore we don't want wp shutting on-off-on when switching over from primary to secondary.
      if (!bPrimaryZoneEnable || m_bZoneSecForce || m_bCtrlValvePriCloseForce)
      {
        // Check if secondary zone requires heating
        if ((bSecondaryZoneEnable || m_bZoneSecForce || m_bCtrlValvePriCloseForce) && !m_bCtrlDaikinDisable)
        {
          if (m_bLowTemperatureSecondaryZone)
          {
            // Enable (disable secondary zone on Daikin, if requested but primary zone doesn't require heating
            m_bDaikinSecondaryZoneOn = ((!bPrimaryZoneEnable && bSecondaryZoneEnable) || m_bZoneSecForce);

            if (!m_bPrimaryZoneValveClose)
            {
              m_bPrimaryZoneValveClose = true;

              // We need to wait until primary zone valve is closed
              if (m_bDaikinSecondaryZoneOn)
                m_iState = STATE_PRIMARY_VALVE_DELAY;
            }
            else if (m_bDaikinSecondaryZoneOn)
            {
              m_bDaikinPrimaryZoneOn = false;
            }
          }
          // When rooms (with floor-heating) are requesting heat, check whether Daikin secondary zone is enabled
          else if ((m_bDaikinSecondaryZoneOn && (m_bRoom1ValveOpenRq || m_bRoom2ValveOpenRq || m_bRoom3ValveOpenRq || m_bRoom4ValveOpenRq)))
          {
            m_bPrimaryZoneValveClose = true;

            if (!m_bDaikinPrimaryZoneOn)
            {
              m_bDaikinPrimaryZoneOn = true;

              // Daikin secondary zone heating is enabled, so disable that first
              m_iState = STATE_DAIKIN_ZONE_SWITCH_DELAY;
            }
            else
            {
              m_bDaikinSecondaryZoneOn = false;
            }
          }
          else if (!m_bPrimaryZoneValveClose)
          {
            m_bPrimaryZoneValveClose = true;

            // Check if Daikin secondary will be enabled below, if so wait till primary valve is closed
            if ((!bPrimaryZoneEnable && bSecondaryZoneEnable) || m_bZoneSecForce)
              m_iState = STATE_PRIMARY_VALVE_DELAY;
          }
          else if ((!bPrimaryZoneEnable && bSecondaryZoneEnable) || m_bZoneSecForce)
          {
            m_bDaikinSecondaryZoneOn = true;

            m_iState = STATE_DAIKIN_ZONE_SWITCH_DELAY;
          }
          else if (m_bDaikinSecondaryZoneOn)
          {
            m_bDaikinPrimaryZoneOn = false;
          }
        }
        else
        {
          m_bPrimaryZoneValveClose = false;
          m_bDaikinPrimaryZoneOn = false;
          m_bDaikinSecondaryZoneOn = false;
          m_iState = STATE_IDLE;
        }
      }
      else
      {
        // We arrive in this block when we *may* start heating primary zone again
        // The following conditions were met:
        // - Primary zone is requesting heat
        // - Secondary zone only is not enabled and secondary zone heating is disabled
        if (!m_bDaikinPrimaryZoneOn)
        {
          m_bDaikinPrimaryZoneOn = true;
          m_iState = STATE_DAIKIN_ZONE_SWITCH_DELAY;
        }
        else if (m_bDaikinSecondaryZoneOn)
        {
          m_bDaikinSecondaryZoneOn = false;

          // Wait for AWT temperature to cool down before opening primary valve
          // FIXME: Perhaps monitor LWT temperature?
          if (!m_bLowTemperatureSecondaryZone)
            m_iState = STATE_LWT_COOL_DOWN_DELAY;
        }
        else
        {
          m_bPrimaryZoneValveClose = false;
        }
      }
    }
    break;

    case STATE_PRIMARY_VALVE_DELAY:
    {
      m_iSMDelayCounter = m_iPrimaryZoneValveDelay;
      m_iState = STATE_DELAY_WAIT;
    }
    break;

    case STATE_DAIKIN_ZONE_SWITCH_DELAY:
    {
      m_iSMDelayCounter = DAIKIN_ZONE_SWITCH_TIME;
      m_iState = STATE_DELAY_WAIT;
    }
    break;

    case STATE_LWT_COOL_DOWN_DELAY:
    {
      m_iSMDelayCounter = m_iLwtCoolDownDelay;
      m_iState = STATE_DELAY_WAIT;
    }
    break;

    case STATE_DELAY_WAIT:
    {
      // Wait for delay counter to expire
      if (--m_iSMDelayCounter == 0)
      {
        m_iState = STATE_IDLE;
      }
    }
  }
}


void CDaikinCtrl::UpdateRelays()
{
  bool bSafeForFloorHeating = !m_bFloorProtection;

  // When Daikin secondary zone uses high temperature, make sure we don't enable floor heated rooms
  if (!m_bLowTemperatureSecondaryZone)
    bSafeForFloorHeating &= (!m_bDaikinSecondaryZoneOn || m_bP1P2CoolingOn); // FIXME: Delay this from SM?

  if ((!m_bDaikinActive || !m_bCtrlEnable) && bSafeForFloorHeating)
  {
    // Idle states: All valve relays off (de-energized), whatever their polarity.
    // NOTE: Differs from the boot state in setup() (primary open, rooms closed) on purpose
    UpdateValveZonePrimaryOpen(PRIMARY_ZONE_VALVE_POLARITY ? false : true);
    UpdateRoom1ValveOpen(ROOM1_VALVE_POLARITY ? false : true);
    UpdateRoom2ValveOpen(ROOM2_VALVE_POLARITY ? false : true);
    UpdateRoom3ValveOpen(ROOM3_VALVE_POLARITY ? false : true);
    UpdateRoom4ValveOpen(ROOM4_VALVE_POLARITY ? false : true);
  }
  else
  {
    UpdateValveZonePrimaryOpen(!m_bPrimaryZoneValveClose && bSafeForFloorHeating);
    UpdateRoom1ValveOpen(m_bRoom1ValveOpenRq && bSafeForFloorHeating);
    UpdateRoom2ValveOpen(m_bRoom2ValveOpenRq && bSafeForFloorHeating);
    UpdateRoom3ValveOpen(m_bRoom3ValveOpenRq && bSafeForFloorHeating);
    UpdateRoom4ValveOpen(m_bRoom4ValveOpenRq && bSafeForFloorHeating);
  }

  const bool bShutdown = m_bFloorProtection && !m_bPrimaryZoneValveClose;
  const bool bDaikinAllowed = m_bCtrlEnable && !m_bCtrlDaikinDisable && !bShutdown && m_iNetworkWatchdogRecoveryCounter == 0;

  // Enable/disable primary zone heating on Daikin
  UpdateDaikinZonePrimaryEnable(m_bDaikinPrimaryZoneOn && bDaikinAllowed);

  // FIXME?: Instead of selecting secondary curve, we can also increase AWT deviation but only when primary zone is active

  // Enable/disable secondary zone heating on Daikin
  UpdateDaikinZoneSecondaryEnable(m_bDaikinSecondaryZoneOn && bDaikinAllowed);

#ifdef DAIKIN_PREFERENTIAL_RELAY
  digitalWrite(DAIKIN_PREFERENTIAL_RELAY, m_bCtrlGasOnly ? HIGH : LOW);
#endif
}


// Runs every 1 ms
void CDaikinCtrl::Loop()
{
  // Update uptime
  m_upTime.Update();

  // Run timed control loop
  if (m_loopTimer > CONTROL_LOOP_TIME_MS)
  {
    if (m_iFloorProtectionCounter > 0)
    {
      if (--m_iFloorProtectionCounter == 0)
      {
        m_bFloorProtection = false;
      }
    }

    UpdateSecondaryEnable();
    Update();

    m_loopTimer = 0;
  }

  MqttPublishValues();

  // Leaving water max. 0 = disabled (hardware max. temp. sensor (if any) still applies)
  const bool bLeavingWaterMaxEnabled = (m_fLeavingWaterMax != 0.0f);

  bool bLeavingWaterTooHigh = bLeavingWaterMaxEnabled && (m_fP1P2LeavingWaterTemp > m_fLeavingWaterMax);
#ifdef HARDWARE_MAX_TEMP_SENSOR
  bLeavingWaterTooHigh |= !digitalRead(HARDWARE_MAX_TEMP_SENSOR);
#endif
  if (bLeavingWaterTooHigh)
  {
    // Abort any running protection delay
    m_iFloorProtectionCounter = 0;

    if (!m_bFloorProtection)
    {
      // Leaving water temperature too high, enable protection
      m_bFloorProtection = true;

      UpdateLeavingWaterTooHigh(true);
    }
  }
  else
  {
    UpdateLeavingWaterTooHigh(false);

    if (m_bFloorProtection &&
        (!bLeavingWaterMaxEnabled || m_fP1P2LeavingWaterTemp < m_fLeavingWaterMax - LEAVING_WATER_MAX_MARGIN))
    {
      // Start protection delay (once, it's counted down by the timed control loop)
      if (m_iFloorProtectionCounter == 0)
      {
        m_iFloorProtectionCounter = m_iFloorProtectionDelay;
      }
    }
    else
    {
      // Abort any running protection delay (temperature not below margin (anymore))
      m_iFloorProtectionCounter = 0;
    }
  }

  UpdateRelays();
}
