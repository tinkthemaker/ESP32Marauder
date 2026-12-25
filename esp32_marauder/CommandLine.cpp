#include "CommandLine.h"
#ifdef HAS_SD
  #include <ff.h>
#endif
#include "NeuralCore.h"
#include "AskScreen.h"
#include "SdStreamProtocol.h"
#include "mbedtls/base64.h"
#include "mbedtls/md5.h"

// GCOVR_EXCL_START -- serial protocol output depends on Arduino Serial.
namespace {
  bool parseFiniteNumber(const String& value, double& parsed) {
    char* end = nullptr;
    parsed = strtod(value.c_str(), &end);
    return end != value.c_str() && *end == '\0' && isfinite(parsed);
  }
  bool validTransactionId(const String& transaction_id) {
    if (transaction_id.length() == 0 || transaction_id.length() > 40)
      return false;

    for (size_t i = 0; i < transaction_id.length(); i++) {
      char c = transaction_id.charAt(i);
      if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
            (c >= 'a' && c <= 'z') || c == '-' || c == '_' || c == '.'))
        return false;
    }
    return true;
  }

  void machineResult(
    const String& transaction_id,
    const char* command,
    const char* status,
    const char* code,
    size_t files = 0,
    size_t bytes = 0,
    bool rebooting = false
  ) {
    Serial.printf(
      "@MARAUDER:{\"protocol\":1,\"tx\":\"%s\",\"command\":\"%s\","
      "\"status\":\"%s\",\"code\":\"%s\",\"files\":%u,\"bytes\":%u,"
      "\"rebooting\":%s}\n",
      transaction_id.c_str(), command, status, code,
      (unsigned)files, (unsigned)bytes, rebooting ? "true" : "false"
    );
  }

  const char* storageErrorCode(uint8_t error, const char* fallback) {
    if (error == 1)
      return "SD_NOT_READY";
    if (error == 2)
      return "BACKUP_NOT_FOUND";
    return fallback;
  }
}
// GCOVR_EXCL_STOP

// Brightness functions defined in esp32_marauder.ino
#ifndef HAS_MINI_SCREEN
  extern void brightnessCycle();
  extern uint8_t getBrightnessLevel();
#endif

void CommandLine::RunSetup() {
  #ifndef MARAUDER_V8
    Serial.println(this->ascii_art);
  #endif

  Serial.println(F("\n\n--------------------------------\n"));
  Serial.println(F("         ESP32 Marauder      \n"));
  Serial.println("            " + version_number + "\n");
  Serial.println(F("       By: justcallmekoko\n"));
  Serial.println(F("--------------------------------\n\n"));
  
  Serial.print("> ");
}

String CommandLine::getSerialInput() {
  String input = "";

  if (Serial.available() > 0)
    input = Serial.readStringUntil('\n');

  input.trim();
  return input;
}

void CommandLine::main(uint32_t currentTime) {
  String input = this->getSerialInput();

  this->runCommand(input);

  if (input != "")
    Serial.print("> ");
}

LinkedList<String> CommandLine::parseCommand(String input, char* delim) {
  LinkedList<String> cmd_args;

  bool inQuote = false;
  bool inApostrophe = false;
  String buffer = "";

  for (int i = 0; i < input.length(); i++) {
    char c = input.charAt(i);

    if (c == '"') {
      // Check if the quote is within an apostrophe
      if (inApostrophe) {
        buffer += c;
      } else {
        inQuote = !inQuote;
      }
    } else if (c == '\'') {
      // Check if the apostrophe is within a quote
      if (inQuote) {
        buffer += c;
      } else {
        inApostrophe = !inApostrophe;
      }
    } else if (!inQuote && !inApostrophe && strchr(delim, c) != NULL) {
      cmd_args.add(buffer);
      buffer = "";
    } else {
      buffer += c;
    }
  }

  // Add the last argument
  if (!buffer.isEmpty()) {
    cmd_args.add(buffer);
  }

  return cmd_args;
}

int CommandLine::argSearch(LinkedList<String>* cmd_args_list, const char* key) {
  if (!cmd_args_list || !key)
    return -1;

  for (int i = 0; i < cmd_args_list->size(); i++) {
    if (strcmp(cmd_args_list->get(i).c_str(), key) == 0)
      return i;
  }

  return -1;
}

bool CommandLine::checkValueExists(LinkedList<String>* cmd_args_list, int index) {
  if (index < cmd_args_list->size() - 1)
    return true;
    
  return false;
}

bool CommandLine::inRange(int max, int index) {
  if ((index >= 0) && (index < max))
    return true;

  return false;
}

/*bool CommandLine::apSelected() {
  for (int i = 0; i < access_points->size(); i++) {
    if (access_points->get(i).selected)
      return true;
  }

  return false;
}*/

bool CommandLine::hasSSIDs() {
  if (ssids->size() == 0)
    return false;

  return true;
}

void CommandLine::showCounts(int selected, int unselected) {
  Serial.print((String) selected + " selected");
  
  if (unselected != -1) 
    Serial.print(", " + (String) unselected + " unselected");
  
  Serial.println("");
}

String CommandLine::toLowerCase(String str) {
  String result = str;
  for (int i = 0; i < str.length(); i++) {
    int charValue = str.charAt(i);
    if (charValue >= 65 && charValue <= 90) { // ASCII codes for uppercase letters
      charValue += 32;
      result.setCharAt(i, char(charValue));
    }
  }
  return result;
}

void CommandLine::filterAccessPoints(String filter) {
  int count_selected = 0;
  int count_unselected = 0;

  // Split the filter string into individual filters
  LinkedList<String> filters;
  int start = 0;
  int end = filter.indexOf(" or ");
  while (end != -1) {
    filters.add(filter.substring(start, end));
    start = end + 4;
    end = filter.indexOf(" or ", start);
  }
  filters.add(filter.substring(start));

  // Loop over each access point and check if it matches any of the filters
  for (int i = 0; i < access_points->size(); i++) {
    AccessPoint access_point = access_points->get(i);
    bool matchesFilter = false;
    for (int j = 0; j < filters.size(); j++) {
      String f = toLowerCase(filters.get(j));
      if (f.substring(0, 7) == "equals ") {
        String ssidEquals = f.substring(7);
        if ((ssidEquals.charAt(0) == '\"' && ssidEquals.charAt(ssidEquals.length() - 1) == '\"' && ssidEquals.length() > 1) ||
            (ssidEquals.charAt(0) == '\'' && ssidEquals.charAt(ssidEquals.length() - 1) == '\'' && ssidEquals.length() > 1)) {
          ssidEquals = ssidEquals.substring(1, ssidEquals.length() - 1);
        }
        if (access_point.essid.equalsIgnoreCase(ssidEquals)) {
          matchesFilter = true;
          break;
        }
      } else if (f.substring(0, 9) == "contains ") {
        String ssidContains = f.substring(9);
        if ((ssidContains.charAt(0) == '\"' && ssidContains.charAt(ssidContains.length() - 1) == '\"' && ssidContains.length() > 1) ||
            (ssidContains.charAt(0) == '\'' && ssidContains.charAt(ssidContains.length() - 1) == '\'' && ssidContains.length() > 1)) {
          ssidContains = ssidContains.substring(1, ssidContains.length() - 1);
        }
        String essid = toLowerCase(access_point.essid);
        if (essid.indexOf(ssidContains) != -1) {
          matchesFilter = true;
          break;
        }
      }
    }
    // Toggles the selected state of the AP
    access_point.selected = matchesFilter;
    access_points->set(i, access_point);

    if (matchesFilter) {
      count_selected++;
    } else {
      count_unselected++;
    }
  }

  this->showCounts(count_selected, count_unselected);
}

void CommandLine::startScanFromCLI(int scan_mode, uint16_t color, const char* scan_name) {
  Serial.print(F("Starting"));
  Serial.print(scan_name);
  Serial.print(F(". Stop with "));
  Serial.println(STOPSCAN_CMD);
  #ifdef HAS_SCREEN
    if (!neural_obj.ownsScreen()) {
      display_obj.clearScreen();
      menu_function_obj.drawStatusBar();
    }
  #endif
  wifi_scan_obj.StartScan(scan_mode, color);
}

void CommandLine::runCommand(String input) {
  if (input == "") return;

  if(wifi_scan_obj.scanning() && wifi_scan_obj.currentScanMode == WIFI_SCAN_GPS_NMEA){
    if(input != STOPSCAN_CMD) return;    
  }
  else
    Serial.println("#" + input);

  LinkedList<String> cmd_args = this->parseCommand(input, " ");
  
  //// Admin commands
  // Help
  if (cmd_args.get(0) == HELP_CMD) {
    Serial.println(HELP_HEAD);
    Serial.println(HELP_CH_CMD);
    Serial.println(HELP_SETTINGS_CMD);
    Serial.println(HELP_GEOFENCE_CMD);
    Serial.println(HELP_CLEARAP_CMD_A);
    Serial.println(HELP_REBOOT_CMD);
    Serial.println(HELP_UPDATE_CMD_A);
    Serial.println(HELP_LS_CMD);
    #ifdef HAS_SD
      Serial.println(HELP_SD_STREAM_CMD);
      Serial.println(HELP_SD_RM_CMD);
      Serial.println(HELP_SD_MKDIR_CMD);
      Serial.println(HELP_SD_MV_CMD);
      Serial.println(HELP_SD_STAT_CMD);
      Serial.println(HELP_SD_MD5_CMD);
      Serial.println(HELP_SD_WRITE_CMD);
    #endif
    Serial.println(HELP_AUTORUN_CMD);
    // GCOVR_EXCL_START -- hardware-only command help entry.
    Serial.println(HELP_PROTOCOL_INFO_CMD);
    Serial.println(HELP_PING_INFO_CMD);
    Serial.println(HELP_STATUS_CMD);
    Serial.println(HELP_STREAM_CMD);
    Serial.println(HELP_BLELOG_CMD);
    Serial.println(HELP_ALERTS_CMD);
    Serial.println(HELP_CLOCK_CMD);
    Serial.println(HELP_SAY_CMD);
    #ifdef MARAUDER_CARDPUTER
      Serial.println(HELP_HUB_CMD);
    #endif
    Serial.println(HELP_PROFILE_CMD);
    Serial.println(HELP_MISSION_CMD);
    Serial.println(HELP_WATCHLIST_CMD);
    Serial.println(HELP_AUDIO_CMD);
    Serial.println(HELP_IR_CMD);
    Serial.println(HELP_HUD_CMD);
    Serial.println(HELP_BJORN_CMD);
    #ifdef HAS_SD
      Serial.println(HELP_BACKUP_SPIFFS_CMD);
      Serial.println(HELP_BACKUP_STATUS_CMD);
      Serial.println(HELP_RESTORE_SPIFFS_CMD);
    #endif
    // GCOVR_EXCL_STOP
    Serial.println(HELP_LED_CMD);
    Serial.println(HELP_GPS_DATA_CMD);
    Serial.println(HELP_GPS_CMD);
    Serial.println(HELP_NMEA_CMD);
    Serial.println(HELP_GPS_POI_CMD);
    Serial.println(HELP_GPS_TRACKER_CMD);
    Serial.println(HELP_RECON_CMD);
    
    // WiFi sniff/scan
    Serial.println(HELP_EVIL_PORTAL_CMD);
    Serial.println(HELP_KARMA_CMD);
    Serial.println(HELP_PACKET_COUNT_CMD);
    Serial.println(HELP_PING_CMD);
    Serial.println(HELP_ARP_SCAN_CMD);
    Serial.println(HELP_PORT_SCAN_CMD);
    Serial.println(HELP_SIGSTREN_CMD);
    Serial.println(HELP_SCAN_ALL_CMD);
    //Serial.println(HELP_SCANSTA_CMD);
    Serial.println(HELP_SNIFF_RAW_CMD);
    Serial.println(HELP_SNIFF_BEACON_CMD);
    Serial.println(HELP_SNIFF_PROBE_CMD);
    Serial.println(HELP_SNIFF_PWN_CMD);
    Serial.println(HELP_SNIFF_PINESCAN_CMD);
    Serial.println(HELP_SNIFF_MULTISSID_CMD);
    Serial.println(HELP_SNIFF_DEAUTH_CMD);
    Serial.println(HELP_SNIFF_PMKID_CMD);
    Serial.println(HELP_SNIFF_SAE_CMD);
    Serial.println(HELP_REMOTE_ID_CMD);
    #if defined(HAS_CSI_MOTION)
      Serial.println(HELP_CSI_MOTION_CMD);
    #endif
    Serial.println(HELP_STOPSCAN_CMD);
    #ifdef HAS_GPS
      Serial.println(HELP_WARDRIVE_CMD);
      Serial.println(HELP_WARDRIVEPOI_CMD);
    #endif
    Serial.println(HELP_MAC_TRACK_CMD);
    
    // WiFi attack
    Serial.println(HELP_ATTACK_CMD);
    
    // WiFi Aux
    Serial.println(HELP_INFO_CMD);
    Serial.println(HELP_LIST_AP_CMD_A);
    Serial.println(HELP_LIST_AP_CMD_B);
    Serial.println(HELP_LIST_AP_CMD_C);
    Serial.println(HELP_LIST_AP_CMD_D);
    Serial.println(HELP_LIST_AP_CMD_E);
    Serial.println(HELP_LIST_AP_CMD_F);
    Serial.println(HELP_LIST_AP_CMD_G);
    Serial.println(HELP_LIST_AP_CMD_H);
    Serial.println(HELP_LIST_AP_CMD_I);
    Serial.println(HELP_LIST_AP_CMD_J);
    Serial.println(HELP_SEL_CMD_A);
    Serial.println(HELP_SSID_CMD_A);
    Serial.println(HELP_SSID_CMD_B);
    Serial.println(HELP_SAVE_CMD);
    Serial.println(HELP_LOAD_CMD);
    Serial.println(HELP_JOIN_CMD);
    Serial.println(HELP_MAC_CMD_A);
    Serial.println(HELP_MAC_CMD_B);
    Serial.println(HELP_MAC_CMD_C);
    Serial.println(HELP_MAC_CMD_D);
    Serial.println(HELP_ADD_CMD_A);
    Serial.println(HELP_ADD_CMD_B);
    Serial.println(HELP_UPLOAD_CMD);

    // Bluetooth sniff/scan
    #ifdef HAS_BT
      Serial.println(HELP_BT_SNIFF_CMD);
      Serial.println(HELP_BT_SPAM_CMD);
      Serial.println(HELP_BT_FINDMY_CMD);
      Serial.println(HELP_BT_SPOOFAT_CMD);
      Serial.println(HELP_BT_SKIM_CMD);
    #endif
    Serial.println(HELP_BRIGHTNESS_CMD);
    Serial.println(HELP_FOOT);
    return;
  }

  // Stop Scan
  if (cmd_args.get(0) == STOPSCAN_CMD) {
    int f_arg = this->argSearch(&cmd_args, "-f");
    
    uint8_t old_scan_mode=wifi_scan_obj.currentScanMode;

    if (f_arg != -1) {
      WiFi.disconnect(true);
      delay(100);
    }

    // A mission stops its own scan between steps; that must not end the mission.
    if (!neural_obj.isMissionStepping()) neural_obj.stopMission();
    wifi_scan_obj.StartScan(WIFI_SCAN_OFF);
    recon_obj.stop();

    if(old_scan_mode == WIFI_SCAN_GPS_NMEA)
      Serial.println(F("END OF NMEA STREAM"));
    else if(old_scan_mode == WIFI_SCAN_GPS_DATA)
      Serial.println(F("Stopping GPS data updates"));
    else
      Serial.println(F("Stopping WiFi tran/recv"));

    // If we don't do this, the text and button coordinates will be off
    #ifdef HAS_SCREEN
      if (neural_obj.isHudActive()) {
        neural_obj.renderHud(true);
      } else if (!neural_obj.ownsScreen()) {
        display_obj.init();
        menu_function_obj.changeMenu(menu_function_obj.current_menu);
      }
    #endif
  }
  else if (cmd_args.get(0) == RECON_CMD) {
    if (cmd_args.size() < 2 || cmd_args.get(1) == "status") {
      Serial.println(recon_obj.active() ? F("active") : F("stopped"));
    }
    else if (cmd_args.get(1) == "stop") {
      recon_obj.stop();
      wifi_scan_obj.StartScan(WIFI_SCAN_OFF);
      Serial.println(F("stopped"));
    }
    else {
      if (wifi_scan_obj.scanning()) {
        Serial.println(F("Stop the current scan before starting Recon"));
      }
      else if (cmd_args.get(1) == "wifi") {
        if (recon_obj.start(ReconMode::WIFI_RECON)) Serial.println(F("active"));
      }
      #ifdef HAS_BT
        else if (cmd_args.get(1) == "ble") {
          if (recon_obj.start(ReconMode::BLE_RECON)) Serial.println(F("active"));
        }
      #endif
      else Serial.println(HELP_RECON_CMD);
    }
  }
  else if (cmd_args.get(0) == GPS_DATA_CMD) {
    #ifdef HAS_GPS
      if (gps_obj.getGpsModuleStatus()) {
        Serial.print(F("Getting GPS Data. Stop with "));
        Serial.println((String)STOPSCAN_CMD);
        wifi_scan_obj.currentScanMode = WIFI_SCAN_GPS_DATA;
        #ifdef HAS_SCREEN
          menu_function_obj.changeMenu(&menu_function_obj.gpsInfoMenu);
        #endif
        wifi_scan_obj.StartScan(WIFI_SCAN_GPS_DATA, TFT_CYAN);
      }
    #endif
  }
  else if (cmd_args.get(0) == GPS_CMD) {
    #ifdef HAS_GPS
      if (gps_obj.getGpsModuleStatus()) {
        int get_arg = this->argSearch(&cmd_args, "-g");
        int track_arg = this->argSearch(&cmd_args, "-t");
        int nmea_arg = this->argSearch(&cmd_args, "-n");

        if (get_arg != -1) {
          String gps_info = cmd_args.get(get_arg + 1);

          if (gps_info == "fix")
            Serial.println("Fix: " + gps_obj.getFixStatusAsString());
          else if (gps_info == "sat")
            Serial.println("Sats: " + gps_obj.getNumSatsString());
          else if (gps_info == "lat")
            Serial.println("Lat: " + gps_obj.getLat());
          else if (gps_info == "lon")
            Serial.println("Lon: " + gps_obj.getLon());
          else if (gps_info == "alt")
            Serial.println("Alt: " + (String)gps_obj.getAlt());
          else if (gps_info == "accuracy")
            Serial.println("Accuracy: " + (String)gps_obj.getAccuracy());
          else if (gps_info == "date")
            Serial.println("Date/Time: " + gps_obj.getDatetime());
          else if (gps_info == "text"){
            Serial.println(gps_obj.getText());
          }
          else if (gps_info == "nmea"){
            int notparsed_arg = this->argSearch(&cmd_args, "-p");
            int notimp_arg = this->argSearch(&cmd_args, "-i");
            int recd_arg = this->argSearch(&cmd_args, "-r");
            if(notparsed_arg == -1 && notimp_arg == -1 && recd_arg == -1){
              gps_obj.sendSentence(Serial, gps_obj.generateGXgga().c_str());
              gps_obj.sendSentence(Serial, gps_obj.generateGXrmc().c_str());
            }
            else if(notparsed_arg == -1 && notimp_arg == -1)
              Serial.println(gps_obj.getNmea());
            else if(notparsed_arg == -1)
              Serial.println(gps_obj.getNmeaNotimp());
            else
              Serial.println(gps_obj.getNmeaNotparsed());
          }
          else
            Serial.println(F("You did not provide a valid argument"));
        }
        else if(nmea_arg != -1){
          String nmea_type = cmd_args.get(nmea_arg + 1);

          if (nmea_type == "native" || nmea_type == "all" || nmea_type == "gps" || nmea_type == "glonass"
              || nmea_type == "galileo" || nmea_type == "navic" || nmea_type == "qzss" || nmea_type == "beidou"){
            if(nmea_type == "beidou"){
              int beidou_bd_arg = this->argSearch(&cmd_args, "-b");
              if(beidou_bd_arg != -1)
                nmea_type="beidou_bd";
            }
            gps_obj.setType(nmea_type);
            Serial.print(F("GPS Output Type Set To: "));
            Serial.println(nmea_type);
          }
        }
        else if (track_arg != -1) {
          wifi_scan_obj.currentScanMode = GPS_TRACKER;
          #ifdef HAS_SCREEN
            menu_function_obj.changeMenu(&menu_function_obj.gpsInfoMenu);
          #endif
          wifi_scan_obj.StartScan(GPS_TRACKER, TFT_CYAN);
        }
        else if(cmd_args.size()>1)
          Serial.println(F("You did not provide a valid flag"));
      }
    #endif
  }
  else if (cmd_args.get(0) == NMEA_CMD) {
    #ifdef HAS_GPS
      if (gps_obj.getGpsModuleStatus()) {
        #ifdef HAS_SCREEN
          menu_function_obj.changeMenu(&menu_function_obj.gpsInfoMenu);
        #endif
        wifi_scan_obj.currentScanMode = WIFI_SCAN_GPS_NMEA;
        wifi_scan_obj.StartScan(WIFI_SCAN_GPS_NMEA, TFT_CYAN);
      }
    #endif
  }
  // LED command
  else if (cmd_args.get(0) == LED_CMD) {
    int hex_arg = this->argSearch(&cmd_args, "-s");
    int pat_arg = this->argSearch(&cmd_args, "-p");
    #if defined(PIN) && defined(HAS_NEOPIXEL_LED) 
      if (hex_arg != -1) {
        String hexstring = cmd_args.get(hex_arg + 1);
        int number = (int)strtol(&hexstring[1], NULL, 16);
        int r = number >> 16;
        int g = number >> 8 & 0xFF;
        int b = number & 0xFF;
        //Serial.println(r);
        //Serial.println(g);
        //Serial.println(b);
        led_obj.setColor(r, g, b);
        led_obj.setMode(MODE_CUSTOM);
        neural_obj.notifyManualLedOverride(true);
      }
      else if (pat_arg != -1) {
        String pat_name = cmd_args.get(pat_arg + 1);
        pat_name.toLowerCase();
        if (pat_name == "rainbow") {
          neural_obj.notifyManualLedOverride(false);
          led_obj.setMode(MODE_RAINBOW);
        }
        else if (pat_name == "auto") {
          neural_obj.notifyManualLedOverride(false);
          led_obj.setMode(MODE_CUSTOM);
        }
      }
    #endif
  }
  // ls command
  else if (cmd_args.get(0) == LS_CMD) {
    #ifdef HAS_SD
      bool json_mode = this->argSearch(&cmd_args, "--json") != -1;
      String path = "/";
      for (int i = 1; i < cmd_args.size(); ++i) {
        if (cmd_args.get(i) != "--json") {
          path = cmd_args.get(i);
          break;
        }
      }
      if (!path.startsWith("/")) path = "/" + path;

      if (!json_mode) {
        sd_obj.listDir(path);
      } else {
        if (!sd_obj.supported) {
          Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"ls\",\"status\":\"error\",\"code\":\"SD_NOT_READY\"}"));
          return;
        }
        if (wifi_scan_obj.scanning()) {
          Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"ls\",\"status\":\"error\",\"code\":\"BUSY\"}"));
          return;
        }
        File dir = SD.open(path);
        if (!dir || !dir.isDirectory()) {
          if (dir) dir.close();
          Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"ls\",\"status\":\"error\",\"code\":\"NOT_FOUND\"}"));
          return;
        }
        Serial.print(F("@MARAUDER:{\"protocol\":1,\"command\":\"ls\",\"status\":\"success\",\"path\":\""));
        Serial.print(NeuralCore::escapeJson(path));
        Serial.print(F("\",\"entries\":["));
        dir.close();
        // Read FatFs directly: it returns size and date with each name. The File
        // API looks every file up again, which took a minute for 500 files.
        FF_DIR listing;
        FILINFO info;
        String base = path;
        while (base.endsWith("/")) base.remove(base.length() - 1);
        bool first = true;
        if (f_opendir(&listing, ("0:" + (base.length() ? base : String("/"))).c_str()) == FR_OK) {
          while (f_readdir(&listing, &info) == FR_OK && info.fname[0]) {
            if (info.fattrib & AM_HID) continue;
            struct tm modified = {};
            modified.tm_year = (info.fdate >> 9) + 80;
            modified.tm_mon = ((info.fdate >> 5) & 15) - 1;
            modified.tm_mday = info.fdate & 31;
            modified.tm_hour = info.ftime >> 11;
            modified.tm_min = (info.ftime >> 5) & 63;
            modified.tm_sec = (info.ftime & 31) * 2;
            if (!first) Serial.print(',');
            first = false;
            Serial.printf(
              "{\"name\":\"%s\",\"path\":\"%s\",\"dir\":%s,\"size\":%u,\"mtime\":%u}",
              NeuralCore::escapeJson(info.fname).c_str(),
              NeuralCore::escapeJson(base + "/" + info.fname).c_str(),
              (info.fattrib & AM_DIR) ? "true" : "false",
              static_cast<unsigned int>(info.fsize),
              static_cast<unsigned int>(mktime(&modified))
            );
          }
          f_closedir(&listing);
        }
        Serial.println(F("]}"));
      }
    #endif
  }
  // Stream an SD file through a machine-readable, base64-framed serial protocol.
  else if (cmd_args.get(0) == SD_STREAM_CMD) {
    #ifdef HAS_SD
      if (wifi_scan_obj.scanning()) {
        Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"sdstream\",\"status\":\"error\",\"code\":\"BUSY\"}"));
        return;
      }
      if (!sd_obj.supported) {
        Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"sdstream\",\"status\":\"error\",\"code\":\"SD_NOT_READY\"}"));
        return;
      }
      if (cmd_args.size() < 2 || cmd_args.get(1).length() == 0) {
        Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"sdstream\",\"status\":\"error\",\"code\":\"PATH_REQUIRED\"}"));
        return;
      }

      String path = cmd_args.get(1);
      if (!path.startsWith("/")) path = "/" + path;
      File input = sd_obj.getFile(path);
      if (!input || input.isDirectory()) {
        if (input) input.close();
        Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"sdstream\",\"status\":\"error\",\"code\":\"FILE_NOT_FOUND\"}"));
        return;
      }

      const size_t expected_size = input.size();
      size_t total = 0;
      uint32_t crc = marauder::kSdStreamCrc32Initial;
      uint8_t raw[marauder::kSdStreamChunkSize];
      unsigned char encoded[marauder::kSdStreamEncodedBufferSize];
      bool success = true;

      Serial.printf(
        "@MARAUDER:{\"protocol\":1,\"command\":\"sdstream\",\"status\":\"begin\","
        "\"encoding\":\"base64\",\"bytes\":%u}\n",
        static_cast<unsigned int>(expected_size)
      );

      while (input.available()) {
        const int bytes_read = input.read(raw, sizeof(raw));
        if (bytes_read <= 0) {
          success = false;
          break;
        }
        size_t encoded_size = 0;
        const int result = mbedtls_base64_encode(
          encoded, sizeof(encoded), &encoded_size, raw, bytes_read);
        if (result != 0) {
          success = false;
          break;
        }
        crc = marauder::sdStreamCrc32Update(crc, raw, bytes_read);
        total += static_cast<size_t>(bytes_read);
        Serial.print(F("@MARAUDER:DATA:"));
        Serial.write(encoded, encoded_size);
        Serial.println();
        delay(0);
      }
      input.close();

      if (!success || total != expected_size) {
        Serial.printf(
          "@MARAUDER:{\"protocol\":1,\"command\":\"sdstream\",\"status\":\"error\","
          "\"code\":\"READ_FAILED\",\"bytes\":%u}\n",
          static_cast<unsigned int>(total)
        );
        return;
      }

      crc = marauder::sdStreamCrc32Finish(crc);
      neural_obj.notifySyncActivity();
      Serial.printf(
        "@MARAUDER:{\"protocol\":1,\"command\":\"sdstream\",\"status\":\"success\","
        "\"bytes\":%u,\"crc32\":\"%08x\"}\n",
        static_cast<unsigned int>(total), static_cast<unsigned int>(crc)
      );
    #else
      Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"sdstream\",\"status\":\"error\",\"code\":\"SD_NOT_SUPPORTED\"}"));
    #endif
  }
  // SD file management commands for agent/host control. All output is framed JSON.
  else if (cmd_args.get(0) == SD_RM_CMD || cmd_args.get(0) == SD_MKDIR_CMD ||
           cmd_args.get(0) == SD_MV_CMD || cmd_args.get(0) == SD_STAT_CMD ||
           cmd_args.get(0) == SD_MD5_CMD) {
    #ifdef HAS_SD
      const String cmd = cmd_args.get(0);
      if (wifi_scan_obj.scanning()) {
        Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"%s\",\"status\":\"error\",\"code\":\"BUSY\"}\n", cmd.c_str());
        return;
      }
      if (!sd_obj.supported) {
        Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"%s\",\"status\":\"error\",\"code\":\"SD_NOT_READY\"}\n", cmd.c_str());
        return;
      }
      String path = cmd_args.size() > 1 ? cmd_args.get(1) : "";
      if (path.length() == 0) {
        Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"%s\",\"status\":\"error\",\"code\":\"PATH_REQUIRED\"}\n", cmd.c_str());
        return;
      }
      if (!path.startsWith("/")) path = "/" + path;

      if (cmd == SD_RM_CMD) {
        File f = SD.open(path);
        if (!f) {
          Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"rm\",\"status\":\"error\",\"code\":\"NOT_FOUND\"}"));
          return;
        }
        bool is_dir = f.isDirectory();
        f.close();
        bool ok = is_dir ? SD.rmdir(path) : SD.remove(path);
        Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"rm\",\"status\":\"%s\"%s}\n",
                      ok ? "success" : "error",
                      ok ? "" : ",\"code\":\"FAILED\"");
      }
      else if (cmd == SD_MKDIR_CMD) {
        bool ok = SD.mkdir(path);
        Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"mkdir\",\"status\":\"%s\"%s}\n",
                      ok ? "success" : "error",
                      ok ? "" : ",\"code\":\"FAILED\"");
      }
      else if (cmd == SD_MV_CMD) {
        if (cmd_args.size() < 3) {
          Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"mv\",\"status\":\"error\",\"code\":\"ARGS_REQUIRED\"}"));
          return;
        }
        String dest = cmd_args.get(2);
        if (!dest.startsWith("/")) dest = "/" + dest;
        bool ok = SD.rename(path, dest);
        Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"mv\",\"status\":\"%s\"%s}\n",
                      ok ? "success" : "error",
                      ok ? "" : ",\"code\":\"FAILED\"");
      }
      else if (cmd == SD_STAT_CMD) {
        File f = SD.open(path);
        if (!f) {
          Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"stat\",\"status\":\"error\",\"code\":\"NOT_FOUND\"}"));
          return;
        }
        Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"stat\",\"status\":\"success\",\"size\":%u,\"dir\":%s,\"mtime\":%u}\n",
                      static_cast<unsigned int>(f.size()),
                      f.isDirectory() ? "true" : "false",
                      static_cast<unsigned int>(f.getLastWrite()));
        f.close();
      }
      else if (cmd == SD_MD5_CMD) {
        File f = SD.open(path);
        if (!f || f.isDirectory()) {
          if (f) f.close();
          Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"md5\",\"status\":\"error\",\"code\":\"NOT_FOUND\"}"));
          return;
        }
        mbedtls_md5_context ctx;
        mbedtls_md5_init(&ctx);
        mbedtls_md5_starts(&ctx);
        uint8_t buf[512];
        while (f.available()) {
          int n = f.read(buf, sizeof(buf));
          if (n <= 0) break;
          mbedtls_md5_update(&ctx, buf, n);
        }
        uint8_t digest[16];
        mbedtls_md5_finish(&ctx, digest);
        mbedtls_md5_free(&ctx);
        f.close();
        Serial.print(F("@MARAUDER:{\"protocol\":1,\"command\":\"md5\",\"status\":\"success\",\"md5\":\""));
        for (int i = 0; i < 16; i++) Serial.printf("%02x", digest[i]);
        Serial.println(F("\"}"));
      }
    #else
      Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"%s\",\"status\":\"error\",\"code\":\"SD_NOT_SUPPORTED\"}\n", cmd_args.get(0).c_str());
    #endif
  }
  // Receive a file through the framed base64 protocol — symmetric twin of sdstream.
  // Host sends: @MARAUDER:DATA:<base64> lines, then @MARAUDER:END:<crc32hex>.
  else if (cmd_args.get(0) == SD_WRITE_CMD) {
    #ifdef HAS_SD
      if (wifi_scan_obj.scanning()) {
        Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"sdwrite\",\"status\":\"error\",\"code\":\"BUSY\"}"));
        return;
      }
      if (!sd_obj.supported) {
        Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"sdwrite\",\"status\":\"error\",\"code\":\"SD_NOT_READY\"}"));
        return;
      }
      if (cmd_args.size() < 2 || cmd_args.get(1).length() == 0) {
        Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"sdwrite\",\"status\":\"error\",\"code\":\"PATH_REQUIRED\"}"));
        return;
      }
      String path = cmd_args.get(1);
      if (!path.startsWith("/")) path = "/" + path;
      File out = SD.open(path, FILE_WRITE);
      if (!out) {
        Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"sdwrite\",\"status\":\"error\",\"code\":\"OPEN_FAILED\"}"));
        return;
      }

      String path_escaped = path;
      path_escaped.replace("\\", "\\\\");
      path_escaped.replace("\"", "\\\"");
      Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"sdwrite\",\"status\":\"begin\",\"path\":\"%s\"}\n", path_escaped.c_str());
      Serial.flush();
      #ifdef ARDUINO_USB_CDC_ON_BOOT
        Serial.setRxBufferSize(8192);
      #endif

      size_t total = 0;
      uint32_t crc = marauder::kSdStreamCrc32Initial;
      String error_code = "";
      String end_crc = "";
      const unsigned long deadline_idle_ms = 15000;
      unsigned long last_rx = millis();

      while (end_crc.length() == 0 && error_code.length() == 0) {
        if (millis() - last_rx > deadline_idle_ms) { error_code = "TIMEOUT"; break; }
        if (!Serial.available()) {
          delay(1);
          continue;
        }
        String line = Serial.readStringUntil('\n');
        line.trim();
        if (line.length() == 0) continue;

        if (line.startsWith("@MARAUDER:DATA:")) {
          last_rx = millis();
          String b64 = line.substring(strlen("@MARAUDER:DATA:"));
          size_t enc_len = b64.length();
          uint8_t decoded[192 + 8];
          size_t dec_len = 0;
          int res = mbedtls_base64_decode(decoded, sizeof(decoded), &dec_len,
                                          (const unsigned char*)b64.c_str(), enc_len);
          if (res != 0 || dec_len > 192) { error_code = "BAD_DATA"; break; }
          if (out.write(decoded, dec_len) != dec_len) { error_code = "WRITE_FAILED"; break; }
          crc = marauder::sdStreamCrc32Update(crc, decoded, dec_len);
          total += dec_len;
        }
        else if (line.startsWith("@MARAUDER:END:")) {
          end_crc = line.substring(strlen("@MARAUDER:END:"));
          end_crc.toLowerCase();
        }
      }
      out.close();
      #ifdef ARDUINO_USB_CDC_ON_BOOT
        Serial.setRxBufferSize(256);
      #endif

      if (error_code.length() > 0 || end_crc.length() == 0) {
        SD.remove(path);
        Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"sdwrite\",\"status\":\"error\",\"code\":\"%s\",\"bytes\":%u}\n",
                      error_code.length() ? error_code.c_str() : "ABORTED",
                      static_cast<unsigned int>(total));
        return;
      }

      crc = marauder::sdStreamCrc32Finish(crc);
      char crc_hex[9];
      snprintf(crc_hex, sizeof(crc_hex), "%08x", crc);
      if (end_crc != String(crc_hex)) {
        SD.remove(path);
        Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"sdwrite\",\"status\":\"error\",\"code\":\"CRC_MISMATCH\",\"bytes\":%u,\"crc32\":\"%s\"}\n",
                      static_cast<unsigned int>(total), crc_hex);
        return;
      }

      neural_obj.notifySyncActivity();
      Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"sdwrite\",\"status\":\"success\",\"bytes\":%u,\"crc32\":\"%s\"}\n",
                    static_cast<unsigned int>(total), crc_hex);
    #else
      Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"sdwrite\",\"status\":\"error\",\"code\":\"SD_NOT_SUPPORTED\"}"));
    #endif
  }
  // GCOVR_EXCL_START -- requires mounted SPIFFS and SD filesystems.
  else if (cmd_args.get(0) == PROTOCOL_INFO_CMD) {
    int machine_arg = this->argSearch(&cmd_args, "--machine");
    String transaction_id = machine_arg >= 0 && machine_arg + 1 < cmd_args.size()
      ? cmd_args.get(machine_arg + 1) : "";
    if (machine_arg >= 0 && !validTransactionId(transaction_id))
      machineResult(transaction_id, PROTOCOL_INFO_CMD, "error", "INVALID_TRANSACTION");
    else {
      String tx_field = machine_arg >= 0
        ? "\"tx\":\"" + transaction_id + "\","
        : "";
      #ifdef HAS_SD
        Serial.printf(
          "@MARAUDER:{\"protocol\":1,%s\"command\":\"protocolinfo\","
          "\"status\":\"success\",\"code\":\"OK\",\"brand\":\"NEURAL MARAUDER\","
          "\"firmware\":\"%s\","
          "\"capabilities\":[\"spiffs-backup\",\"spiffs-backup-status\","
          "\"spiffs-restore\",\"sd-stream\",\"sd-write\",\"sd-mgmt\","
          "\"autorun\",\"ping\",\"status\",\"ls-json\",\"list-json\","
          "\"ndjson-stream\",\"ble-jsonl\",\"profiles\",\"missions\","
          "\"watchlist\",\"alerts\",\"clock\",\"say\",\"audio\",\"ir\",\"agent-hud\",\"bjorn-hud\",\"battery\",\"neopixel\""
          #ifdef MARAUDER_CARDPUTER
            ",\"hub-ask\""
          #endif
          "],"
          "\"backupPath\":\"/spiffs\"}\n",
          tx_field.c_str(), version_number.c_str()
        );
      #else
        Serial.printf(
          "@MARAUDER:{\"protocol\":1,%s\"command\":\"protocolinfo\","
          "\"status\":\"success\",\"code\":\"OK\",\"brand\":\"NEURAL MARAUDER\","
          "\"firmware\":\"%s\","
          "\"capabilities\":[\"ping\",\"status\",\"list-json\",\"ndjson-stream\","
          "\"profiles\",\"missions\",\"watchlist\"]}\n",
          tx_field.c_str(), version_number.c_str()
        );
      #endif
    }
  }
  else if (cmd_args.get(0) == BACKUP_SPIFFS_CMD ||
           cmd_args.get(0) == BACKUP_STATUS_CMD ||
           cmd_args.get(0) == RESTORE_SPIFFS_CMD) {
    uint8_t operation = cmd_args.get(0) == BACKUP_SPIFFS_CMD ? 0 :
                        cmd_args.get(0) == BACKUP_STATUS_CMD ? 1 : 2;
    const char* command = operation == 0 ? BACKUP_SPIFFS_CMD :
                          operation == 1 ? BACKUP_STATUS_CMD : RESTORE_SPIFFS_CMD;
    int machine_arg = this->argSearch(&cmd_args, "--machine");
    String transaction_id = machine_arg >= 0 && machine_arg + 1 < cmd_args.size()
      ? cmd_args.get(machine_arg + 1) : "";
    bool machine = machine_arg >= 0;
    if (machine && !validTransactionId(transaction_id)) {
      machineResult(transaction_id, command, "error", "INVALID_TRANSACTION");
      return;
    }
    #ifdef HAS_SD
      size_t files = 0;
      size_t bytes = 0;
      uint8_t error = 0;
      if (machine && operation != 1)
        machineResult(transaction_id, command, "started", "OK");
      else if (!machine && operation != 1)
        Serial.printf("SPIFFS %s started\n", operation == 0 ? "backup" : "restore");

      bool success = sd_obj.migrateSPIFFS(operation, files, bytes, error);
      if (machine) {
        if (success)
          machineResult(transaction_id, command, "success", "OK", files, bytes, operation == 2);
        else {
          const char* fallback = operation == 0 ? "BACKUP_FAILED" :
                                 operation == 1 ? "BACKUP_INSPECTION_FAILED" : "RESTORE_FAILED";
          machineResult(transaction_id, command, "error", storageErrorCode(error, fallback));
        }
      }
      else if (success) {
        const char* action = operation == 0 ? "backup complete" :
                             operation == 1 ? "backup status" : "restore complete";
        Serial.printf("SPIFFS %s: %u files, %u bytes%s\n", action,
                      static_cast<unsigned int>(files),
                      static_cast<unsigned int>(bytes),
                      operation == 2 ? "; rebooting" : "");
      }
      else {
        const char* fallback = operation == 0 ? "BACKUP_FAILED" :
                               operation == 1 ? "BACKUP_INSPECTION_FAILED" : "RESTORE_FAILED";
        Serial.printf("SPIFFS %s failed: %s\n",
                      operation == 0 ? "backup" : operation == 1 ? "backup status" : "restore",
                      storageErrorCode(error, fallback));
      }
      if (success && operation == 2) {
        delay(1000);
        ESP.restart();
      }
    #else
      if (machine)
        machineResult(transaction_id, command, "error", "SD_NOT_SUPPORTED");
      else
        Serial.println(F("SD Card NOT Supported"));
    #endif
  }
  // GCOVR_EXCL_STOP

  // Channel command
  else if (cmd_args.get(0) == CH_CMD) {
    // Search for channel set arg
    int ch_set = this->argSearch(&cmd_args, "-s");

    if (ch_set != -1) {
      wifi_scan_obj.set_channel = cmd_args.get(ch_set + 1).toInt();
      wifi_scan_obj.changeChannel();
      Serial.println(wifi_scan_obj.set_channel);
    }
    Serial.println(wifi_scan_obj.set_channel);
  }
  // Clear APs
  else if (cmd_args.get(0) == CLEARAP_CMD) {
    int ap_sw = this->argSearch(&cmd_args, "-a"); // APs
    int ss_sw = this->argSearch(&cmd_args, "-s"); // SSIDs
    int cl_sw = this->argSearch(&cmd_args, "-c"); // Stations

    if (ap_sw != -1) {
      #ifdef HAS_SCREEN
        menu_function_obj.changeMenu(&menu_function_obj.clearAPsMenu);
      #endif
      wifi_scan_obj.RunClearAPs();
    }

    if (ss_sw != -1) {
      #ifdef HAS_SCREEN
        menu_function_obj.changeMenu(&menu_function_obj.clearSSIDsMenu);
      #endif
      wifi_scan_obj.RunClearSSIDs();
    }

    if (cl_sw != -1) {
      #ifdef HAS_SCREEN
        menu_function_obj.changeMenu(&menu_function_obj.clearAPsMenu);
      #endif
      wifi_scan_obj.RunClearStations();
    }
  }

  else if (cmd_args.get(0) == UPLOAD_CMD) {
    #ifdef HAS_DIRECT_UPLOAD
      int dest_sw = this->argSearch(&cmd_args, "-d");
      String upload_dest_arg = cmd_args.get(dest_sw + 1);
      int upload_dest = -1;

      if (upload_dest_arg == "wdg")
        upload_dest = WDG_UPLOAD;
      else if (upload_dest_arg == "wigle")
        upload_dest = WIGLE_UPLOAD;
      else if (upload_dest_arg == "both")
        upload_dest = BOTH_UPLOAD;

      if (upload_dest > -1) {
        if (!wifi_scan_obj.joinSavedWiFi(false)) {
          Serial.println(F("Failed to connect to saved WiFi"));
          return;
        }
        delay(1000);
        for (int i = 0; i < sd_obj.sd_files->size(); i++) {
          if (sd_obj.sd_files->get(i).startsWith("wardrive_") || sd_obj.sd_files->get(i).startsWith("wigle-")) {
            if (!sd_obj.sd_files->get(i).endsWith(".wigle") && !sd_obj.sd_files->get(i).endsWith(".wdg") && !sd_obj.sd_files->get(i).endsWith(".gpx")) {
              Serial.println("Uploading " + sd_obj.sd_files->get(i) + "...");
              if (wifi_scan_obj.uploadFile("/" + sd_obj.sd_files->get(i), true, upload_dest)) {
                Serial.println("Upload OK");
              } else {
                Serial.println("WiGLE failed");
              }
            }
          }
        }
        WiFi.disconnect(true);
        delay(100);
        wifi_scan_obj.StartScan(WIFI_SCAN_OFF, TFT_RED);

        Serial.println("Upload complete");
      }
    #else
      Serial.println("Direct upload not supported");
    #endif
  }

  else if (cmd_args.get(0) == SETTINGS_CMD) {
    int ss_sw = this->argSearch(&cmd_args, "-s"); // Set setting
    int re_sw = this->argSearch(&cmd_args, "-r"); // Reset setting
    int en_sw = this->argSearch(&cmd_args, "enable"); // enable setting
    int da_sw = this->argSearch(&cmd_args, "disable"); // disable setting

    if (re_sw != -1) {
      settings_obj.createDefaultSettings(SPIFFS);
      return;
    }

    if (ss_sw == -1) {
      settings_obj.printJsonSettings(settings_obj.getSettingsString());
    }
    else {
      bool result = false;
      String setting_name = cmd_args.get(ss_sw + 1);
      if (en_sw != -1)
        result = settings_obj.saveSetting<bool>(setting_name.c_str(), true);
      else if (da_sw != -1)
        result = settings_obj.saveSetting<bool>(setting_name.c_str(), false);
      else
        return;

      if (!result) {
        Serial.print(F("Could not successfully update setting \""));
        Serial.println(setting_name + "\"");
        return;
      }
    }
  }

  else if (cmd_args.get(0) == AUTORUN_CMD) {
    int ss_sw = this->argSearch(&cmd_args, "-s"); // Set autorun command
    int cl_sw = this->argSearch(&cmd_args, "-c"); // Clear autorun command

    // -s consumes the rest of the line, so it must win over -c: a stored
    // command may itself take a -c flag (e.g. "sniffpmkid -c 1").
    if (ss_sw != -1) {
      if (!this->checkValueExists(&cmd_args, ss_sw)) {
        Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"autorun\",\"status\":\"error\",\"code\":\"ARGS_REQUIRED\"}"));
        return;
      }
      String autorun_value = "";
      for (int i = ss_sw + 1; i < cmd_args.size(); i++) {
        if (autorun_value.length() > 0) autorun_value += " ";
        autorun_value += cmd_args.get(i);
      }
      // Commands that restart the chip or block boot are unsafe to autorun.
      String first_arg = cmd_args.get(ss_sw + 1);
      if (first_arg == REBOOT_CMD || first_arg == UPDATE_CMD ||
          first_arg == SD_WRITE_CMD || first_arg == "settings") {
        Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"autorun\",\"status\":\"error\",\"code\":\"UNSAFE_CMD\"}"));
        return;
      }
      if (settings_obj.saveSetting<bool>("AutorunCmd", autorun_value)) {
        String escaped = autorun_value;
        escaped.replace("\\", "\\\\");
        escaped.replace("\"", "\\\"");
        Serial.println("@MARAUDER:{\"protocol\":1,\"command\":\"autorun\",\"status\":\"success\",\"value\":\"" + escaped + "\"}");
      }
      else
        Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"autorun\",\"status\":\"error\",\"code\":\"SAVE_FAILED\"}"));
    }
    else if (cl_sw != -1) {
      settings_obj.saveSetting<bool>("AutorunCmd", String(""));
      Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"autorun\",\"status\":\"success\",\"value\":\"\"}"));
    }
    else {
      String current = settings_obj.loadSetting<String>("AutorunCmd");
      String escaped = current;
      escaped.replace("\\", "\\\\");
      escaped.replace("\"", "\\\"");
      Serial.println("@MARAUDER:{\"protocol\":1,\"command\":\"autorun\",\"status\":\"success\",\"value\":\"" + escaped + "\"}");
    }
  }

  else if (cmd_args.get(0) == PING_INFO_CMD) {
    Serial.printf(
      "@MARAUDER:{\"protocol\":1,\"command\":\"ping\",\"status\":\"success\","
      "\"brand\":\"NEURAL MARAUDER\",\"version\":\"%s\",\"uptime_ms\":%lu,"
      "\"scanning\":%s}\n",
      NEURAL_VERSION, (unsigned long)millis(),
      wifi_scan_obj.scanning() ? "true" : "false"
    );
  }
  else if (cmd_args.get(0) == STATUS_CMD) {
    Serial.println(neural_obj.statusJson());
  }
  else if (cmd_args.get(0) == STREAM_CMD) {
    String act = cmd_args.size() > 1 ? cmd_args.get(1) : "status";
    act.toLowerCase();
    if (act == "on") neural_obj.setStreamJson(true);
    else if (act == "off") neural_obj.setStreamJson(false);
    else if (act != "status") {
      Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"stream\",\"status\":\"error\",\"code\":\"INVALID_ARG\"}"));
      return;
    }
    Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"stream\",\"status\":\"success\",\"enabled\":%s}\n",
                  neural_obj.isStreamJson() ? "true" : "false");
  }
  else if (cmd_args.get(0) == ALERTS_CMD) {
    Serial.println("@MARAUDER:{\"protocol\":1,\"command\":\"alerts\",\"status\":\"success\",\"items\":" +
                   neural_obj.alertsJson() + "}");
  }
  else if (cmd_args.get(0) == CLOCK_CMD) {
    if (cmd_args.size() > 1 && !NeuralCore::setEpoch(strtoul(cmd_args.get(1).c_str(), nullptr, 10))) {
      Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"clock\",\"status\":\"error\",\"code\":\"INVALID_ARG\"}"));
      return;
    }
    Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"clock\",\"status\":\"success\",\"epoch\":%lu}\n",
                  (unsigned long)NeuralCore::epochNow());
  }
  else if (cmd_args.get(0) == SAY_CMD) {
    // The rest of the line as typed, so quotes and spacing survive
    String text = input.substring(strlen(SAY_CMD));
    text.trim();
    neural_obj.showMessage(text);
    Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"say\",\"status\":\"success\"}"));
  }
  #ifdef MARAUDER_CARDPUTER
    else if (cmd_args.get(0) == HUB_CMD) {
      const char* problem = cmd_args.size() == 5
          ? ask_obj.receive(cmd_args.get(1).c_str(), cmd_args.get(2).c_str(), cmd_args.get(3).c_str(),
                            cmd_args.get(4).c_str())
          : "ARGS_REQUIRED";
      if (problem)
        Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"hub\",\"status\":\"error\",\"code\":\"%s\"}\n", problem);
      else
        Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"hub\",\"status\":\"success\"}"));
    }
  #endif
  else if (cmd_args.get(0) == BLELOG_CMD) {
    String act = cmd_args.size() > 1 ? cmd_args.get(1) : "status";
    act.toLowerCase();
    if (act == "start") {
      if (!neural_obj.startBleLog()) {
        Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"blelog\",\"status\":\"error\",\"code\":\"SD_NOT_READY\"}"));
        return;
      }
    } else if (act == "stop") {
      neural_obj.stopBleLog();
    } else if (act != "status") {
      Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"blelog\",\"status\":\"error\",\"code\":\"INVALID_ARG\"}"));
      return;
    }
    Serial.printf(
      "@MARAUDER:{\"protocol\":1,\"command\":\"blelog\",\"status\":\"success\","
      "\"active\":%s,\"path\":\"%s\",\"logged\":%lu,\"unique\":%lu}\n",
      neural_obj.isBleLogActive() ? "true" : "false",
      NeuralCore::escapeJson(neural_obj.bleLogPath()).c_str(),
      (unsigned long)neural_obj.bleLoggedTotal(),
      (unsigned long)neural_obj.bleLoggedUnique()
    );
  }
  else if (cmd_args.get(0) == PROFILE_CMD) {
    String act = cmd_args.size() > 1 ? cmd_args.get(1) : "list";
    act.toLowerCase();
    if (act == "list") {
      Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"profile\",\"status\":\"success\",\"profiles\":[\"probe\",\"ble\",\"watchdog\",\"wardrive\",\"stealth\",\"patrol\"]}"));
    } else if (act == "run" && cmd_args.size() >= 3) {
      String pname = cmd_args.get(2);
      if (neural_obj.runProfile(pname)) {
        if (neural_obj.isMissionStepping()) return; // A mission step, not a request
        Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"profile\",\"status\":\"success\",\"active\":\"%s\"}\n",
                      NeuralCore::escapeJson(pname).c_str());
      } else {
        Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"profile\",\"status\":\"error\",\"code\":\"UNKNOWN_PROFILE\"}"));
      }
    } else {
      Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"profile\",\"status\":\"error\",\"code\":\"ARGS_REQUIRED\"}"));
    }
  }
  else if (cmd_args.get(0) == MISSION_CMD) {
    String act = cmd_args.size() > 1 ? cmd_args.get(1) : "status";
    act.toLowerCase();
    if (act == "start" && cmd_args.size() >= 3) {
      bool loop_m = this->argSearch(&cmd_args, "--loop") != -1;
      if (neural_obj.startMission(cmd_args.get(2), loop_m)) {
        Serial.print(F("@MARAUDER:{\"protocol\":1,\"command\":\"mission\",\"status\":\"success\",\"mission\":"));
        Serial.print(neural_obj.missionStatusJson());
        Serial.println("}");
      } else {
        Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"mission\",\"status\":\"error\",\"code\":\"INVALID_OR_LOW_SD\"}"));
      }
    } else if (act == "stop") {
      neural_obj.stopMission();
      if (wifi_scan_obj.scanning()) {
        wifi_scan_obj.StartScan(WIFI_SCAN_OFF);
        recon_obj.stop();
      }
      Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"mission\",\"status\":\"success\",\"active\":false}"));
    } else {
      Serial.print(F("@MARAUDER:{\"protocol\":1,\"command\":\"mission\",\"status\":\"success\",\"mission\":"));
      Serial.print(neural_obj.missionStatusJson());
      Serial.println("}");
    }
  }
  else if (cmd_args.get(0) == WATCHLIST_CMD) {
    String act = cmd_args.size() > 1 ? cmd_args.get(1) : "list";
    act.toLowerCase();
    if (act == "add" && cmd_args.size() >= 4) {
      String kind = cmd_args.get(2);
      kind.toLowerCase();
      String pat = "";
      for (int i = 3; i < cmd_args.size(); ++i) {
        if (pat.length()) pat += " ";
        pat += cmd_args.get(i);
      }
      bool ok = false;
      if (kind == "mac") ok = neural_obj.addWatchItem(true, pat);
      else if (kind == "ssid") ok = neural_obj.addWatchItem(false, pat);
      else {
        Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"watchlist\",\"status\":\"error\",\"code\":\"INVALID_TYPE\"}"));
        return;
      }
      if (!ok) {
        Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"watchlist\",\"status\":\"error\",\"code\":\"FULL_OR_INVALID\"}"));
        return;
      }
    } else if (act == "rm" && cmd_args.size() >= 3) {
      if (!neural_obj.removeWatchItem(cmd_args.get(2).toInt())) {
        Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"watchlist\",\"status\":\"error\",\"code\":\"NOT_FOUND\"}"));
        return;
      }
    } else if (act == "clear") {
      neural_obj.clearWatchlist();
    } else if (act != "list") {
      Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"watchlist\",\"status\":\"error\",\"code\":\"ARGS_REQUIRED\"}"));
      return;
    }
    Serial.print(F("@MARAUDER:{\"protocol\":1,\"command\":\"watchlist\",\"status\":\"success\",\"items\":"));
    Serial.print(neural_obj.watchlistJson());
    Serial.println("}");
  }
  else if (cmd_args.get(0) == AUDIO_CMD) {
    String act = cmd_args.size() > 1 ? cmd_args.get(1) : "status";
    act.toLowerCase();
    if (act == "mute") neural_obj.setAudioMuted(true);
    else if (act == "unmute") neural_obj.setAudioMuted(false);
    else if (act == "beep") neural_obj.playBeep();
    else if (act == "chime") neural_obj.playChime();
    else if (act == "alert") neural_obj.playAlert();
    else if (act == "siren") neural_obj.playSiren();
    else if (act != "status") {
      Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"audio\",\"status\":\"error\",\"code\":\"INVALID_ARG\"}"));
      return;
    }
    Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"audio\",\"status\":\"success\",\"muted\":%s}\n",
                  neural_obj.isAudioMuted() ? "true" : "false");
  }
  else if (cmd_args.get(0) == IR_CMD) {
    String act = cmd_args.size() > 1 ? cmd_args.get(1) : "";
    act.toLowerCase();
    if (act == "nec" && cmd_args.size() >= 4) {
      uint16_t addr = (uint16_t)strtoul(cmd_args.get(2).c_str(), nullptr, 16);
      uint8_t cmd = (uint8_t)strtoul(cmd_args.get(3).c_str(), nullptr, 16);
      bool ok = neural_obj.sendIrNec(addr, cmd);
      Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"ir\",\"status\":\"%s\",\"proto\":\"nec\",\"addr\":\"0x%04x\",\"cmd\":\"0x%02x\"}\n",
                    ok ? "success" : "error", (unsigned)addr, (unsigned)cmd);
    } else if (act == "raw" && cmd_args.size() >= 4) {
      uint32_t freq = (uint32_t)cmd_args.get(2).toInt();
      String seq = cmd_args.get(3);
      uint16_t timings[64];
      size_t n = 0;
      int pos = 0;
      while (pos < (int)seq.length() && n < 64) {
        int c = seq.indexOf(',', pos);
        String tok = (c < 0) ? seq.substring(pos) : seq.substring(pos, c);
        pos = (c < 0) ? seq.length() : c + 1;
        long v = tok.toInt();
        if (v > 0 && v <= 65535) timings[n++] = (uint16_t)v;
      }
      bool ok = neural_obj.sendIrRaw(freq, timings, n);
      Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"ir\",\"status\":\"%s\",\"proto\":\"raw\",\"pulses\":%u}\n",
                    ok ? "success" : "error", (unsigned)n);
    } else {
      Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"ir\",\"status\":\"error\",\"code\":\"ARGS_REQUIRED\"}"));
    }
  }
  else if (cmd_args.get(0) == HUD_CMD) {
    String act = cmd_args.size() > 1 ? cmd_args.get(1) : "toggle";
    act.toLowerCase();
    if (act == "on") neural_obj.setHudActive(true);
    else if (act == "off") neural_obj.setHudActive(false);
    else if (act == "toggle") neural_obj.setHudActive(!neural_obj.isHudActive());
    else {
      Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"hud\",\"status\":\"error\",\"code\":\"INVALID_ARG\"}"));
      return;
    }
    Serial.printf("@MARAUDER:{\"protocol\":1,\"command\":\"hud\",\"status\":\"success\",\"active\":%s}\n",
                  neural_obj.isHudActive() ? "true" : "false");
  }
  else if (cmd_args.get(0) == BJORN_CMD) {
    String act = cmd_args.size() > 1 ? cmd_args.get(1) : "status";
    act.toLowerCase();
    if (act == "sync" && cmd_args.size() >= 9) {
      uint16_t lan_hosts = (uint16_t)cmd_args.get(2).toInt();
      uint16_t alive_hosts = (uint16_t)cmd_args.get(3).toInt();
      uint16_t open_ports = (uint16_t)cmd_args.get(4).toInt();
      uint16_t alerts = (uint16_t)cmd_args.get(5).toInt();
      uint32_t xp = (uint32_t)strtoul(cmd_args.get(6).c_str(), nullptr, 10);
      uint16_t epoch = (uint16_t)cmd_args.get(7).toInt();
      String mode = cmd_args.get(8);
      String note = "";
      for (int i = 9; i < cmd_args.size(); ++i) {
        if (note.length()) note += " ";
        note += cmd_args.get(i);
      }
      neural_obj.updateBjornTelemetry(lan_hosts, alive_hosts, open_ports, alerts,
                                      xp, epoch, mode.c_str(), note.c_str());
    } else if (act == "off") {
      neural_obj.clearBjornLink();
    } else if (act != "status") {
      Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"bjorn\",\"status\":\"error\",\"code\":\"ARGS_REQUIRED\"}"));
      return;
    }
    Serial.println(neural_obj.bjornStatusJson());
  }

  else if (cmd_args.get(0) == REBOOT_CMD)
    ESP.restart();

  //// WiFi/Bluetooth Scan/Attack commands
  if (!wifi_scan_obj.scanning()) {
    // Dump pcap/log to serial too, valid for all scan/attack commands
    wifi_scan_obj.save_serial = this->argSearch(&cmd_args, "-serial") != -1;

    // Signal strength scan
    if (cmd_args.get(0) == SIGSTREN_CMD) {
      int bt_sw = this->argSearch(&cmd_args, "-b");
      int wf_sw = this->argSearch(&cmd_args, "-w");
      int st_sw = this->argSearch(&cmd_args, "-s");
      int at_sw = this->argSearch(&cmd_args, "-t");
      int fl_sw = this->argSearch(&cmd_args, "-f");
      int pn_sw = this->argSearch(&cmd_args, "-p");
      int ms_sw = this->argSearch(&cmd_args, "-m");
      if ((wf_sw > -1) && this->checkValueExists(&cmd_args, wf_sw)) {
        int targ_index = cmd_args.get(wf_sw + 1).toInt();
        if ((targ_index >= 0) && (targ_index < access_points->size())) {
          const AccessPoint& target = access_points->get(targ_index);
          wifi_scan_obj.setFoxHuntTarget(target.bssid, target.essid, target.rssi, target.channel, false);
          this->startScanFromCLI(WIFI_SCAN_SIG_STREN, TFT_GREEN, "Fox Hunt");
        }
      }
      else if ((st_sw > -1) && this->checkValueExists(&cmd_args, st_sw + 1)) {
        int ap_index = cmd_args.get(st_sw + 1).toInt();
        int station_index = cmd_args.get(st_sw + 2).toInt();
        if ((ap_index >= 0) && (ap_index < access_points->size()) &&
            (station_index >= 0) && (station_index < stations->size())) {
          const AccessPoint& target_ap = access_points->get(ap_index);
          bool belongs_to_ap = false;
          for (int i = 0; i < target_ap.stations->size(); i++) {
            if (target_ap.stations->get(i) == station_index) {
              belongs_to_ap = true;
              break;
            }
          }
          if (belongs_to_ap) {
            const Station& target = stations->get(station_index);
            wifi_scan_obj.setFoxHuntTarget(target.mac, macToString(target.mac), -128, target_ap.channel, false);
            this->startScanFromCLI(WIFI_SCAN_SIG_STREN, TFT_GREEN, "Station Fox Hunt");
          }
        }
      }
      else if ((bt_sw > -1) && this->checkValueExists(&cmd_args, bt_sw)) {
        int targ_index = cmd_args.get(bt_sw + 1).toInt();
        if ((targ_index >= 0) && (targ_index < ble_devices->size())) {
          const BleDevice& target = ble_devices->get(targ_index);
          wifi_scan_obj.setFoxHuntTarget(target.mac, target.name, target.rssi, 0, true, macToString(target.mac));
          this->startScanFromCLI(BT_SCAN_FOX_HUNT, TFT_CYAN, "Bluetooth Fox Hunt");
        }
      }
      else if ((at_sw > -1) && this->checkValueExists(&cmd_args, at_sw)) {
        int targ_index = cmd_args.get(at_sw + 1).toInt();
        if ((targ_index >= 0) && (targ_index < airtags->size())) {
          const AirTag& target = airtags->get(targ_index);
          uint8_t mac[6];
          convertMacStringToUint8(target.mac, mac);
          wifi_scan_obj.setFoxHuntTarget(mac, target.mac, target.rssi, 0, true, target.mac);
          this->startScanFromCLI(BT_SCAN_FOX_HUNT, TFT_CYAN, "FindMy Fox Hunt");
        }
      }
      else if ((fl_sw > -1) && this->checkValueExists(&cmd_args, fl_sw)) {
        int targ_index = cmd_args.get(fl_sw + 1).toInt();
        if ((targ_index >= 0) && (targ_index < flippers->size())) {
          const Flipper& target = flippers->get(targ_index);
          uint8_t mac[6];
          convertMacStringToUint8(target.mac, mac);
          wifi_scan_obj.setFoxHuntTarget(mac, target.name.length() ? target.name : target.mac, -128, 0, true, target.mac);
          this->startScanFromCLI(BT_SCAN_FOX_HUNT, TFT_CYAN, "Flipper Zero Fox Hunt");
        }
      }
      else if ((pn_sw > -1) && this->checkValueExists(&cmd_args, pn_sw)) {
        int targ_index = cmd_args.get(pn_sw + 1).toInt();
        if ((targ_index >= 0) && wifi_scan_obj.selectPineScanFoxTarget(targ_index))
          this->startScanFromCLI(WIFI_SCAN_SIG_STREN, TFT_GREEN, "WiFi Pineapple Fox Hunt");
      }
      else if ((ms_sw > -1) && this->checkValueExists(&cmd_args, ms_sw)) {
        int targ_index = cmd_args.get(ms_sw + 1).toInt();
        if ((targ_index >= 0) && wifi_scan_obj.selectMultiSSIDFoxTarget(targ_index))
          this->startScanFromCLI(WIFI_SCAN_SIG_STREN, TFT_GREEN, "MultiSSID Fox Hunt");
      }
      else
        Serial.println(HELP_SIGSTREN_CMD);
    }
    // Packet count
    else if (cmd_args.get(0) == PACKET_COUNT_CMD) {
      this->startScanFromCLI(WIFI_SCAN_PACKET_RATE, TFT_ORANGE, "Packet Count Scan");
    }
    // Geofence configuration
    else if (cmd_args.get(0) == GEOFENCE_CMD) {
      if (cmd_args.size() == 2 && cmd_args.get(1) == "list") {
        bool any = false;
        for (uint8_t i = 0; i < MAX_GEOFENCES; i++) {
          GeofenceConfig fence;
          if (!settings_obj.loadGeofence(i, fence)) continue;
          any = true;
          Serial.printf("%u: %s | %.6f, %.6f | %.2f mi\n", i + 1, fence.name.c_str(), fence.latitude, fence.longitude, fence.radiusMiles);
        }
        if (!any) Serial.println(F("No geofences configured"));
      }
      else if (cmd_args.size() == 3 && cmd_args.get(1) == "clear") {
        const int slot = cmd_args.get(2).toInt();
        if (slot < 1 || slot > MAX_GEOFENCES) Serial.println(F("Invalid slot; use 1-5"));
        else {
          settings_obj.clearGeofence(slot - 1);
          wifi_scan_obj.reloadGeofences();
          Serial.printf("Geofence %d cleared\n", slot);
        }
      }
      else if (cmd_args.size() == 7 && cmd_args.get(1) == "set") {
        const int slot = cmd_args.get(2).toInt();
        double lat, lon, radius;
        GeofenceConfig fence;
        fence.enabled = true;
        fence.name = cmd_args.get(6);
        if (slot < 1 || slot > MAX_GEOFENCES || !parseFiniteNumber(cmd_args.get(3), lat) ||
            !parseFiniteNumber(cmd_args.get(4), lon) || !parseFiniteNumber(cmd_args.get(5), radius)) {
          Serial.println(HELP_GEOFENCE_CMD);
        } else {
          fence.latitude = lat;
          fence.longitude = lon;
          fence.radiusMiles = radius;
          if (!settings_obj.saveGeofence(slot - 1, fence)) Serial.println(F("Invalid geofence: check name, coordinates, and radius"));
          else {
            wifi_scan_obj.reloadGeofences();
            Serial.printf("Geofence %d saved\n", slot);
          }
        }
      }
      else Serial.println(HELP_GEOFENCE_CMD);
    }
    // Wardrive
    else if (cmd_args.get(0) == WARDRIVE_CMD) {
      #ifdef HAS_GPS
        if (gps_obj.getGpsModuleStatus()) {
          //int sta_sw = this->argSearch(&cmd_args, "-s");
          this->startScanFromCLI(WIFI_SCAN_WAR_DRIVE, TFT_GREEN, "Wardrive");
        }
      #else
        Serial.println(F("GPS not supported"));
      #endif
    }
    // Karma
    else if (cmd_args.get(0) == KARMA_CMD) {
      int pr_sw = this->argSearch(&cmd_args, "-p");

      if (pr_sw == -1) {
        return;
      }

      int pr_index = cmd_args.get(pr_sw + 1).toInt();

      if ((pr_index < 0) || (pr_index > probe_req_ssids->size() - 1)) {
        return;
      }

      if (evil_portal_obj.setAP(probe_req_ssids->get(pr_index).essid)) {
        this->startScanFromCLI(WIFI_SCAN_EVIL_PORTAL, TFT_ORANGE, "Karma Attack");
        /*Serial.println(STOPSCAN_CMD);
        #ifdef HAS_SCREEN
          display_obj.clearScreen();
          menu_function_obj.drawStatusBar();
        #endif
        wifi_scan_obj.StartScan(WIFI_SCAN_EVIL_PORTAL, TFT_ORANGE);*/
        wifi_scan_obj.setMac();
      }
      else {
        Serial.println(F("Unable to set AP ESSID"));
        return;
      }

    }
    // AP Scan
    else if (cmd_args.get(0) == EVIL_PORTAL_CMD) {
      int cmd_sw = this->argSearch(&cmd_args, "-c");
      int html_sw = this->argSearch(&cmd_args, "-w");

      if (cmd_sw != -1) {
        String et_command = cmd_args.get(cmd_sw + 1);
        if (et_command == "start") {
          Serial.print(F("Starting Evil Portal. Stop with "));
          Serial.println(STOPSCAN_CMD);
          #ifdef HAS_SCREEN
            display_obj.clearScreen();
            menu_function_obj.drawStatusBar();
          #endif
          if (html_sw != -1) {
            String target_html_name = cmd_args.get(html_sw + 1);
            evil_portal_obj.target_html_name = target_html_name;
            evil_portal_obj.using_serial_html = false;
            Serial.print(F("Set html file as "));
            Serial.println(evil_portal_obj.target_html_name);
          }
          //else {
          //  evil_portal_obj.target_html_name = "index.html";
          //}
          wifi_scan_obj.StartScan(WIFI_SCAN_EVIL_PORTAL, TFT_MAGENTA);
        }
        else if (et_command == "reset") {
          
        }
        else if (et_command == "ack") {
          
        }
        else if (et_command == "sethtml") {
          String target_html_name = cmd_args.get(cmd_sw + 2);
          evil_portal_obj.target_html_name = target_html_name;
          evil_portal_obj.using_serial_html = false;
          Serial.print(F("Set html file as "));
          Serial.println(evil_portal_obj.target_html_name);
        }
        else if (et_command == "sethtmlstr") {
          evil_portal_obj.setHtmlFromSerial();
        }
        else if (et_command == "setap") {
          int target_ap_index = cmd_args.get(cmd_sw + 2).toInt();
          if ((target_ap_index >= 0) && (target_ap_index < access_points->size())) {
            evil_portal_obj.setAP(access_points->get(target_ap_index).essid);
            AccessPoint new_ap = access_points->get(target_ap_index);
            new_ap.selected = true;
            access_points->set(target_ap_index, new_ap);

            evil_portal_obj.ap_index = target_ap_index;
          }
        }
      }
    }
    else if (cmd_args.get(0) == SCAN_ALL_CMD) {
      Serial.print(F("Scanning for APs and Stations. Stop with "));
      Serial.println(STOPSCAN_CMD);
      wifi_scan_obj.StartScan(WIFI_SCAN_AP_STA, TFT_MAGENTA);
    }
    #if defined(HAS_CSI_MOTION)
    else if (cmd_args.get(0) == CSI_MOTION_CMD) {
      if (cmd_args.size() == 3 && cmd_args.get(1) == "start") {
        const int ap_index = cmd_args.get(2).toInt();
        if (ap_index < 0 || ap_index >= access_points->size()) {
          Serial.println(F("Invalid AP index. Run sniffbeacon, stopscan, then list -a."));
        } else {
          const AccessPoint& ap = access_points->get(ap_index);
          if (!csi_motion_obj.start(ap.bssid, ap.essid, ap.channel))
            Serial.println(F("CSI motion start failed"));
        }
      } else if (cmd_args.size() == 2 && cmd_args.get(1) == "recalibrate") {
        if (!csi_motion_obj.active()) Serial.println(F("CSI motion is not running"));
        else {
          csi_motion_obj.recalibrate();
          Serial.println(F("CSI motion recalibration started; keep still for 30 seconds"));
        }
      } else if (cmd_args.size() == 2 && cmd_args.get(1) == "status") {
        if (!csi_motion_obj.active()) Serial.println(F("CSI motion is not running"));
        else csi_motion_obj.printStatus();
      } else {
        Serial.println(HELP_CSI_MOTION_CMD);
      }
    }
    #endif
    // Raw sniff
    else if (cmd_args.get(0) == SNIFF_RAW_CMD)
      this->startScanFromCLI(WIFI_SCAN_RAW_CAPTURE, TFT_WHITE, "Raw sniff");
    // Beacon sniff
    else if (cmd_args.get(0) == SNIFF_BEACON_CMD) {
      this->startScanFromCLI(WIFI_SCAN_AP, TFT_MAGENTA, "Beacon sniff");
    }
    // SAE sniff
    else if (cmd_args.get(0) == SNIFF_SAE_CMD) {
      this->startScanFromCLI(WIFI_SCAN_SAE_COMMIT, TFT_MAGENTA, "Commit sniff");
    }
    // Probe sniff
    else if (cmd_args.get(0) == SNIFF_PROBE_CMD) {
      this->startScanFromCLI(WIFI_SCAN_PROBE, TFT_MAGENTA, "Probe sniff");
    }
    // Deauth sniff
    else if (cmd_args.get(0) == SNIFF_DEAUTH_CMD) {
      this->startScanFromCLI(WIFI_SCAN_DEAUTH, TFT_RED, "Deauth sniff");
    }
    // Pwn sniff
    else if (cmd_args.get(0) == SNIFF_PWN_CMD) {
      this->startScanFromCLI(WIFI_SCAN_PWN, TFT_MAGENTA, "Pwnagotchi sniff");
    }
    // PineScan sniff
    else if (cmd_args.get(0) == SNIFF_PINESCAN_CMD) {
      this->startScanFromCLI(WIFI_SCAN_PINESCAN, TFT_MAGENTA, "Pinescan sniff");
    }
    // MultiSSID sniff
    else if (cmd_args.get(0) == SNIFF_MULTISSID_CMD) {
      this->startScanFromCLI(WIFI_SCAN_MULTISSID, TFT_MAGENTA, "MultiSSID sniff");
    }
    // PMKID sniff
    else if (cmd_args.get(0) == SNIFF_PMKID_CMD) {
      int ch_sw = this->argSearch(&cmd_args, "-c");
      int d_sw = this->argSearch(&cmd_args, "-d"); // Deauth for pmkid
      int l_sw = this->argSearch(&cmd_args, "-l"); // Only run on list

      if (l_sw != -1) {
        if (!wifi_scan_obj.filterActive()) {
          Serial.println("You don't have any targets selected. Use " + (String)SEL_CMD);
          return;
        }
      }
      
      if (ch_sw != -1) {
        wifi_scan_obj.set_channel = cmd_args.get(ch_sw + 1).toInt();
        wifi_scan_obj.changeChannel();
        Serial.println("Set channel: " + (String)wifi_scan_obj.set_channel);
        
      }

      if (d_sw == -1) {
        Serial.println("Starting PMKID sniff on channel " + (String)wifi_scan_obj.set_channel + ". Stop with " + (String)STOPSCAN_CMD);
        wifi_scan_obj.StartScan(WIFI_SCAN_EAPOL, TFT_VIOLET);
      }
      else if ((d_sw != -1) && (l_sw != -1)) {
        Serial.println("Starting TARGETED PMKID sniff with deauthentication on channel " + (String)wifi_scan_obj.set_channel + ". Stop with " + (String)STOPSCAN_CMD);
        wifi_scan_obj.StartScan(WIFI_SCAN_ACTIVE_LIST_EAPOL, TFT_VIOLET);
      }
      else {
        Serial.println("Starting PMKID sniff with deauthentication on channel " + (String)wifi_scan_obj.set_channel + ". Stop with " + (String)STOPSCAN_CMD);
        wifi_scan_obj.StartScan(WIFI_SCAN_ACTIVE_EAPOL, TFT_VIOLET);
      }
    }    
    // MAC Tracking
    else if (cmd_args.get(0) == MAC_TRACK_CMD) {
      this->startScanFromCLI(WIFI_SCAN_DETECT_FOLLOW, TFT_MAGENTA, "MAC Tracker");
      /*Serial.println(STOPSCAN_CMD);
      #ifdef HAS_SCREEN
        display_obj.clearScreen();
        menu_function_obj.drawStatusBar();
      #endif
      wifi_scan_obj.StartScan(WIFI_SCAN_DETECT_FOLLOW, TFT_MAGENTA);*/
    }


  //// MAC Address commands    (Added by H4W9_4)
	// Generate random MAC for AP
    if (cmd_args.get(0) == MAC_CMD_A) {
      #ifdef HAS_SCREEN
        display_obj.clearScreen();
        menu_function_obj.drawStatusBar();
      #endif
      wifi_scan_obj.RunGenerateRandomMac(true);
    }

	  // Generate random MAC for STA
	  else if (cmd_args.get(0) == MAC_CMD_B) {
      //Serial.println("Setting STA MAC: " + macToString(this->sta_mac));
      #ifdef HAS_SCREEN
        display_obj.clearScreen();
        menu_function_obj.drawStatusBar();
      #endif
      wifi_scan_obj.RunGenerateRandomMac(false);
    }

	  // Clone MAC for AP
	  else if (cmd_args.get(0) == MAC_CMD_C) {
      int ap_sw = this->argSearch(&cmd_args, "-a"); // APs
      
      if (ap_sw == -1) {
        return;
      }

      int ap_index = cmd_args.get(ap_sw + 1).toInt();

      if ((ap_index < 0) || (ap_index > access_points->size() - 1)) {
        return;
      }
      
      if (ap_sw != -1) {
        #ifdef HAS_SCREEN
          display_obj.clearScreen();
          menu_function_obj.drawStatusBar();
        #endif
        int filter_ap = cmd_args.get(ap_sw + 1).toInt();
        wifi_scan_obj.RunSetMac(access_points->get(filter_ap).bssid, true);
      }
    }

    // Clone MAC for STA
	  else if (cmd_args.get(0) == MAC_CMD_D) {
      int cl_sw = this->argSearch(&cmd_args, "-s"); // Stations
            
      if (cl_sw == -1)
        return;

      int sta_index = cmd_args.get(cl_sw + 1).toInt();

      if ((sta_index < 0) || (sta_index > stations->size() - 1)) {
        return;
      }

      if (cl_sw != -1) {
        #ifdef HAS_SCREEN
          display_obj.clearScreen();
          menu_function_obj.drawStatusBar();
        #endif
        int filter_sta = cmd_args.get(cl_sw + 1).toInt();
        wifi_scan_obj.RunSetMac(stations->get(filter_sta).mac, false);
      }
    }
    //// End MAC Address commands    (Added by H4W9_4)

    
    //// WiFi attack commands
    // attack
    if (cmd_args.get(0) == ATTACK_CMD) {
      int attack_type_switch = this->argSearch(&cmd_args, "-t"); // Required
      int list_beacon_sw = this->argSearch(&cmd_args, "-l");
      int rand_beacon_sw = this->argSearch(&cmd_args, "-r");
      int ap_beacon_sw = this->argSearch(&cmd_args, "-a");
      int src_addr_sw = this->argSearch(&cmd_args, "-s");
      int dst_addr_sw = this->argSearch(&cmd_args, "-d");
      int targ_sw = this->argSearch(&cmd_args, "-c");
  
      if (attack_type_switch == -1)
        return;
      else {
        String attack_type = cmd_args.get(attack_type_switch + 1);
  
        // Branch on attack type
        if (attack_type == ATTACK_TYPE_DEAUTH) {
          // Default to broadcast
          if ((dst_addr_sw == -1) && (targ_sw == -1)) {
            Serial.println(F("Sending to broadcast..."));
            wifi_scan_obj.dst_mac = "ff:ff:ff:ff:ff:ff";
          }
          // Dest addr specified
          else if (dst_addr_sw != -1) {
            wifi_scan_obj.dst_mac = cmd_args.get(dst_addr_sw + 1);
            Serial.println("Sending to " + wifi_scan_obj.dst_mac + "...");
          }
          // Station list specified
          else if (targ_sw != -1)
            Serial.println(F("Sending to Station list"));

          // Source addr not specified
          if (src_addr_sw == -1) {
            if (!wifi_scan_obj.filterActive()) {
              Serial.println("You don't have any targets selected. Use " + (String)SEL_CMD);
              return;
            }
            #ifdef HAS_SCREEN
              display_obj.clearScreen();
              menu_function_obj.drawStatusBar();
            #endif
            Serial.println("Starting Deauthentication attack. Stop with " + (String)STOPSCAN_CMD);
            // Station list not specified
            if (targ_sw == -1)
              wifi_scan_obj.StartScan(WIFI_ATTACK_DEAUTH, TFT_RED);
            // Station list specified
            else
              wifi_scan_obj.StartScan(WIFI_ATTACK_DEAUTH_TARGETED, TFT_ORANGE);
          }
          // Source addr specified
          else {
            String src_mac_str = cmd_args.get(src_addr_sw + 1);
            sscanf(src_mac_str.c_str(), "%2hhx:%2hhx:%2hhx:%2hhx:%2hhx:%2hhx", 
              &wifi_scan_obj.src_mac[0], &wifi_scan_obj.src_mac[1], &wifi_scan_obj.src_mac[2], &wifi_scan_obj.src_mac[3], &wifi_scan_obj.src_mac[4], &wifi_scan_obj.src_mac[5]);

            #ifdef HAS_SCREEN
              display_obj.clearScreen();
              menu_function_obj.drawStatusBar();
            #endif
            Serial.println("Starting Manual Deauthentication attack. Stop with " + (String)STOPSCAN_CMD);
            wifi_scan_obj.StartScan(WIFI_ATTACK_DEAUTH_MANUAL, TFT_RED);            
          }
        }
        else if (attack_type == ATTACK_TYPE_BM) {
          // Attack all
          if (targ_sw == -1) {
            this->startScanFromCLI(WIFI_ATTACK_BAD_MSG, TFT_RED, "Bad Msg attack against all stations");
            /*Serial.prinln((String)STOPSCAN_CMD);
            #ifdef HAS_SCREEN
              display_obj.clearScreen();
              menu_function_obj.drawStatusBar();
            #endif
            wifi_scan_obj.StartScan(WIFI_ATTACK_BAD_MSG, TFT_RED);*/
          }
          // Target clients
          else {
            this->startScanFromCLI(WIFI_ATTACK_BAD_MSG_TARGETED, TFT_YELLOW, "targeted Bad Msg attack");
            /*Serial.println(STOPSCAN_CMD);
            #ifdef HAS_SCREEN
              display_obj.clearScreen();
              menu_function_obj.drawStatusBar();
            #endif
            wifi_scan_obj.StartScan(WIFI_ATTACK_BAD_MSG_TARGETED, TFT_YELLOW);*/
          }
        }
        else if (attack_type == ATTACK_TYPE_S) {
          // Attack all
          if (targ_sw == -1) {
            this->startScanFromCLI(WIFI_ATTACK_SLEEP, TFT_RED, "Sleep attack against all stations");
            /*Serial.println(STOPSCAN_CMD);
            #ifdef HAS_SCREEN
              display_obj.clearScreen();
              menu_function_obj.drawStatusBar();
            #endif
            wifi_scan_obj.StartScan(WIFI_ATTACK_SLEEP, TFT_RED);*/
          }
          // Target clients
          else {
            this->startScanFromCLI(WIFI_ATTACK_SLEEP_TARGETED, TFT_MAGENTA, "targeted Sleep attack");
            /*Serial.println(STOPSCAN_CMD);
            #ifdef HAS_SCREEN
              display_obj.clearScreen();
              menu_function_obj.drawStatusBar();
            #endif
            wifi_scan_obj.StartScan(WIFI_ATTACK_SLEEP_TARGETED, TFT_MAGENTA);*/
          }
        }
        else if (attack_type == ATTACK_TYPE_BEACON) {
          // spam by list
          if (list_beacon_sw != -1) {
            if (!this->hasSSIDs()) {
              Serial.println("You don't have any SSIDs in your list. Use " + (String)SSID_CMD);
              return;
            }
            #ifdef HAS_SCREEN
              display_obj.clearScreen();
              menu_function_obj.drawStatusBar();
            #endif
            Serial.println("Starting Beacon list spam. Stop with " + (String)STOPSCAN_CMD);
            wifi_scan_obj.StartScan(WIFI_ATTACK_BEACON_LIST, TFT_RED);
          }
          // spam with random
          else if (rand_beacon_sw != -1) {
            #ifdef HAS_SCREEN
              display_obj.clearScreen();
              menu_function_obj.drawStatusBar();
            #endif
            Serial.println("Starting random Beacon spam. Stop with " + (String)STOPSCAN_CMD);
            wifi_scan_obj.StartScan(WIFI_ATTACK_BEACON_SPAM, TFT_ORANGE);
          }
          // Spam from AP list
          else if (ap_beacon_sw != -1) {
            if (!wifi_scan_obj.filterActive()) {
              Serial.println("You don't have any targets selected. Use " + (String)SEL_CMD);
              return;
            }
            #ifdef HAS_SCREEN
              display_obj.clearScreen();
              menu_function_obj.drawStatusBar();
            #endif
            Serial.println("Starting Targeted AP Beacon spam. Stop with " + (String)STOPSCAN_CMD);
            wifi_scan_obj.StartScan(WIFI_ATTACK_AP_SPAM, TFT_MAGENTA);
          }
        }
        else if (attack_type == ATTACK_TYPE_PROBE) {
          if (!wifi_scan_obj.filterActive()) {
            Serial.println("You don't have any targets selected. Use " + (String)SEL_CMD);
            return;
          }
          this->startScanFromCLI(WIFI_ATTACK_AUTH, TFT_RED, "Probe spam");
        }
        else if (attack_type == ATTACK_TYPE_RR) {
          this->startScanFromCLI(WIFI_ATTACK_RICK_ROLL, TFT_YELLOW, "Rick Roll Beacon spam");
        }
        else if (attack_type == ATTACK_TYPE_FUNNY) {
          this->startScanFromCLI(WIFI_ATTACK_FUNNY_BEACON, TFT_CYAN, "Funny SSID Beacon spam");
        }
        else if (attack_type == ATTACK_TYPE_SAE) {
          this->startScanFromCLI(WIFI_ATTACK_SAE_COMMIT, TFT_CYAN, "SAE Commit spam");
        }
        else if (attack_type == ATTACK_TYPE_CSA) {
          this->startScanFromCLI(WIFI_ATTACK_CSA, TFT_CYAN, "Channel Switch Announcement attack");
        }
        else if (attack_type == ATTACK_TYPE_QUIET) {
          this->startScanFromCLI(WIFI_ATTACK_QUIET, TFT_CYAN, "Quite Time attack");
        }
        else {
          return;
        }
      }
    }

    if (cmd_args.get(0) == REMOTE_ID_CMD) {
      String action = cmd_args.size() > 1 ? cmd_args.get(1) : "scan";
      action.toLowerCase();
      if (action == "scan") {
        this->startScanFromCLI(REMOTE_ID_SCAN_ALL, TFT_CYAN, " Remote ID scan");
      }
      else if (action == "list") {
        Serial.println(F("Remote ID devices:"));
        for (size_t i = 0; i < wifi_scan_obj.remoteIdCount(); ++i)
          Serial.println(String(i) + " " + wifi_scan_obj.remoteIdLabel(i));
      }
      else if (action == "track" && cmd_args.size() > 2) {
        const int index = cmd_args.get(2).toInt();
        if (index < 0 || !wifi_scan_obj.selectRemoteIdTarget(index)) {
          Serial.println(F("Invalid Remote ID index"));
        } else {
          this->startScanFromCLI(REMOTE_ID_SCAN_TARGET, TFT_MAGENTA,
                                 " Remote ID target scan");
        }
      }
      else if (action == "clear") {
        wifi_scan_obj.clearRemoteIds();
        Serial.println(F("Remote ID list cleared"));
      }
      else {
        Serial.println(HELP_REMOTE_ID_CMD);
      }
    }

    //// Bluetooth scan/attack commands
    // Bluetooth scan
    if (cmd_args.get(0) == BT_SNIFF_CMD) {
      #ifdef HAS_BT
        int bt_type_sw = this->argSearch(&cmd_args, "-t");

        // Specifying type of bluetooth sniff
        if (bt_type_sw != -1) {
          String bt_type = cmd_args.get(bt_type_sw + 1);

          bt_type.toLowerCase();

          // Airtag sniff
          if (bt_type == "airtag") {
            this->startScanFromCLI(BT_SCAN_AIRTAG, TFT_WHITE, "Airtag sniff");
          }
          else if (bt_type == "ibeacon") {
            this->startScanFromCLI(BT_SCAN_IBEACON, TFT_CYAN, "iBeacon sniff");
          }
          else if (bt_type == "flipper") {
            this->startScanFromCLI(BT_SCAN_FLIPPER, TFT_ORANGE, "Flipper sniff");
          }
          else if (bt_type == "flock") {
            this->startScanFromCLI(BT_SCAN_FLOCK, TFT_ORANGE, "Flock sniff");
          }
          else if (bt_type == "meta") {
            this->startScanFromCLI(BT_SCAN_RAYBAN, TFT_ORANGE, "Meta sniff");
          }
        }
        // General bluetooth sniff
        else {
          this->startScanFromCLI(BT_SCAN_ALL, TFT_GREEN, "Bluetooth scan");
        }
      #else
        Serial.println(F("Bluetooth not supported"));
      #endif
    }
    else if (cmd_args.get(0) == BT_SPOOFAT_CMD) {
      int at_sw = this->argSearch(&cmd_args, "-t");
      if (at_sw != -1) {
        #ifdef HAS_BT
          int target_mac = cmd_args.get(at_sw + 1).toInt();
          if (target_mac < airtags->size()) {
            for (int i = 0; i < airtags->size(); i++) {
              AirTag at = airtags->get(i);
              if (i == target_mac)
                at.selected = true;
              else
                at.selected = false;
              airtags->set(i, at);
            }
            this->startScanFromCLI(BT_SPOOF_AIRTAG, TFT_WHITE, "Spoofing Airtag");
          }
          else {
            return;
          }
        #endif
      }
    }
    else if (cmd_args.get(0) == BT_FINDMY_CMD) {
      #ifdef HAS_NIMBLE_2
      int index_sw = this->argSearch(&cmd_args, "-t");

      if (index_sw != -1) {
        int targ_index = cmd_args.get(index_sw + 1).toInt();
        if (targ_index < airtags->size()) {
          for (int x = 0; x < airtags->size(); x++) {
            AirTag new_atx = airtags->get(x);
            if (x != targ_index)
              new_atx.selected = false;
            else
              new_atx.selected = true;
            airtags->set(x, new_atx);
          }

          wifi_scan_obj.executeFindMySound(false);
        }
      }
      #endif
    }
    else if (cmd_args.get(0) == BT_SPAM_CMD) {
      int bt_type_sw = this->argSearch(&cmd_args, "-t");
      if (bt_type_sw != -1) {
        String bt_type = cmd_args.get(bt_type_sw + 1);

        #ifdef HAS_BT
          if (bt_type == "sourapple") {
            #ifdef HAS_BT
              this->startScanFromCLI(BT_ATTACK_SOUR_APPLE, TFT_GREEN, "Sour Apple attack");
            #endif
          }
          else if (bt_type == "applejuice") {
            #ifdef HAS_BT
              this->startScanFromCLI(BT_ATTACK_APPLE_JUICE, TFT_GREEN, "Apple Juice attack");
            #endif
          }
          else if (bt_type == "windows") {
            #ifdef HAS_BT
              this->startScanFromCLI(BT_ATTACK_SWIFTPAIR_SPAM, TFT_CYAN, "Swiftpair Spam attack");
            #endif
          }
          else if (bt_type == "samsung") {
            #ifdef HAS_BT
              this->startScanFromCLI(BT_ATTACK_SAMSUNG_SPAM, TFT_CYAN, "Samsung Spam attack");
            #endif
          }
          else if (bt_type == "google") {
            #ifdef HAS_BT
              this->startScanFromCLI(BT_ATTACK_GOOGLE_SPAM, TFT_CYAN, "Google Spam attack");
            #endif
          }
          else if (bt_type == "flipper") {
            #ifdef HAS_BT
              this->startScanFromCLI(BT_ATTACK_FLIPPER_SPAM, TFT_ORANGE, "Flipper Spam attack");
            #endif
          }
          else if (bt_type == "all") {
            #ifdef HAS_BT
              this->startScanFromCLI(BT_ATTACK_SPAM_ALL, TFT_MAGENTA, "BT Spam All attack");
            #endif
          }
        #else
          Serial.println(F("Bluetooth not supported"));
        #endif
      }
    }
    // Bluetooth CC Skimmer scan
    else if (cmd_args.get(0) == BT_SKIM_CMD) {
      #ifdef HAS_BT
        this->startScanFromCLI(BT_SCAN_SKIMMERS, TFT_MAGENTA, "Bluetooth CC Skimmer scan");
      #else
        Serial.println(F("Bluetooth not supported"));
      #endif
    }

    // Brightness command
    else if (cmd_args.get(0) == BRIGHTNESS_CMD) {
      #ifndef HAS_MINI_SCREEN
        int c_arg = this->argSearch(&cmd_args, "-c");
        int s_arg = this->argSearch(&cmd_args, "-s");
        if (c_arg != -1) {
          brightnessCycle();
        } else if (s_arg != -1) {
          uint8_t lvl = cmd_args.get(s_arg + 1).toInt();
          if (lvl < 10) {
            extern void brightnessSave(uint8_t level);
            brightnessSave(lvl);
            Serial.print(F("[Brightness] Set to level "));
            Serial.println(lvl);
          } else {
            Serial.println(F("Level must be 0-9"));
          }
        } else {
          Serial.print(F("[Brightness] Current level: "));
          Serial.println(getBrightnessLevel());
        }
      #endif
    }

    // Wardrive POI command
    else if (cmd_args.get(0) == WARDRIVEPOI_CMD) {
      if (wifi_scan_obj.currentScanMode == WIFI_SCAN_WAR_DRIVE ||
          wifi_scan_obj.currentScanMode == WIFI_SCAN_STATION_WAR_DRIVE) {
        if (cmd_args.size() > 1) {
          // Join remaining args as label
          String label = "";
          for (int i = 1; i < cmd_args.size(); i++) {
            if (i > 1) label += " ";
            label += cmd_args.get(i);
          }
          wifi_scan_obj.tagPOI(label.c_str());
        } else {
          wifi_scan_obj.tagPOI(nullptr);
        }
      } 
      //else {
      //  Serial.println(F("No active wardrive. Start wardrive first."));
      //}
    }

    // Update command
    if (cmd_args.get(0) == UPDATE_CMD) {
      int sd_sw = this->argSearch(&cmd_args, "-s"); // SD Update
      if (sd_sw != -1) {
        #ifdef HAS_SD
          if (!sd_obj.supported) {
            Serial.println(F("SD card is not connected."));
            return;
          }
          wifi_scan_obj.currentScanMode = OTA_UPDATE;
          sd_obj.runUpdate();
        #endif
      }
    }
  }

  if (wifi_scan_obj.wifi_connected) {
    // Ping Scan
    if (cmd_args.get(0) == PING_CMD) {
      this->startScanFromCLI(WIFI_PING_SCAN, TFT_GREEN, "Ping Scan");
    }

    // ARP discovery uses the active station netif on both legacy and C5
    // dual-band hardware.
    if (cmd_args.get(0) == ARP_SCAN_CMD) {
      this->startScanFromCLI(WIFI_ARP_SCAN, TFT_CYAN, "ARP Scan");
    }

    // GPS POI
    if (cmd_args.get(0) == GPS_POI_CMD) {
      #ifdef HAS_GPS
        int start_sw = this->argSearch(&cmd_args, "-s");
        int mark_sw = this->argSearch(&cmd_args, "-m");
        int end_sw = this->argSearch(&cmd_args, "-e");

        if (start_sw != -1) {
          wifi_scan_obj.StartScan(GPS_POI, TFT_CYAN);
          wifi_scan_obj.currentScanMode = WIFI_SCAN_OFF;
          #ifdef HAS_SCREEN
            menu_function_obj.changeMenu(&menu_function_obj.gpsPOIMenu);
          #endif
        }
        else if (mark_sw != -1) {
          wifi_scan_obj.currentScanMode = GPS_POI;
          #ifdef HAS_SCREEN
            display_obj.tft.setCursor(0, TFT_HEIGHT / 2);
            display_obj.clearScreen();
          #endif
          if (wifi_scan_obj.RunGPSInfo(true, false, true)) {
            #ifdef HAS_SCREEN
              display_obj.showCenterText("POI Logged", TFT_HEIGHT / 2);
            #endif
          }
          else {
            #ifdef HAS_SCREEN
              display_obj.showCenterText("POI Log Failed", TFT_HEIGHT / 2);
            #endif
          }
          wifi_scan_obj.currentScanMode = WIFI_SCAN_OFF;
          delay(2000);
          //wifi_scan_obj.StartScan(WIFI_SCAN_OFF);
          #ifdef HAS_SCREEN
            menu_function_obj.changeMenu(&menu_function_obj.gpsPOIMenu);
          #endif
        }
        else if (end_sw != -1) {
          wifi_scan_obj.currentScanMode = GPS_POI;
          wifi_scan_obj.StartScan(WIFI_SCAN_OFF);
          #ifdef HAS_SCREEN
            menu_function_obj.changeMenu(menu_function_obj.gpsPOIMenu.parentMenu);
          #endif
        }
      #endif
    }

    // Port Scan
    if (cmd_args.get(0) == PORT_SCAN_CMD) {
      int all_sw = this->argSearch(&cmd_args, "-a");
      int ip_sw = this->argSearch(&cmd_args, "-t");
      int port_sw = this->argSearch(&cmd_args, "-s");

      // Check they specified ip index
      if (ip_sw != -1) {
        int ip_index = cmd_args.get(ip_sw + 1).toInt();

        // Check provided index is in list
        if (ip_index < ipList->size()) {

          // Full port scan
          if (all_sw != -1) {
            wifi_scan_obj.current_scan_ip = ipList->get(ip_index);
            String msg = "Selected: " + ipList->get(ip_index).toString();
            this->startScanFromCLI(WIFI_PORT_SCAN_ALL, TFT_BLUE, msg.c_str());
          }
        }
        else {
          return;
        }
      }
      else if (port_sw != -1) {
        String port_name = cmd_args.get(port_sw + 1);
        port_name.toUpperCase();
        uint8_t target_mode = 0;
        if (port_name == "SSH")
          target_mode = WIFI_SCAN_SSH;
        else if (port_name == "TELNET")
          target_mode = WIFI_SCAN_TELNET;
        else if (port_name == "DNS")
          target_mode = WIFI_SCAN_DNS;
        else if (port_name == "HTTP")
          target_mode = WIFI_SCAN_HTTP;
        else if (port_name == "SMTP")
          target_mode = WIFI_SCAN_SMTP;
        else if (port_name == "HTTPS")
          target_mode = WIFI_SCAN_HTTPS;
        else if (port_name == "RDP")
          target_mode = WIFI_SCAN_RDP;

        if (target_mode != 0) {
          this->startScanFromCLI(target_mode, TFT_CYAN, "port scan");
        }
      }
    }
  }


  int count_selected = 0;
  //// WiFi aux commands
  // List access points
  if (cmd_args.get(0) == LIST_AP_CMD) {
    int ap_sw = this->argSearch(&cmd_args, "-a");
    int ss_sw = this->argSearch(&cmd_args, "-s");
    int cl_sw = this->argSearch(&cmd_args, "-c");
    int at_sw = this->argSearch(&cmd_args, "-t");
    int ip_sw = this->argSearch(&cmd_args, "-i");
    int pr_sw = this->argSearch(&cmd_args, "-p");
    int bt_sw = this->argSearch(&cmd_args, "-b");
    int fl_sw = this->argSearch(&cmd_args, "-f");
    int pn_sw = this->argSearch(&cmd_args, "-x");
    int ms_sw = this->argSearch(&cmd_args, "-m");
    bool json_mode = this->argSearch(&cmd_args, "--json") != -1;

    if (json_mode) {
      if (ap_sw != -1) {
        Serial.print(F("@MARAUDER:{\"protocol\":1,\"command\":\"list\",\"kind\":\"ap\",\"status\":\"success\",\"items\":["));
        for (int i = 0; i < access_points->size(); i++) {
          AccessPoint ap = access_points->get(i);
          if (i > 0) Serial.print(',');
          Serial.printf(
            "{\"index\":%d,\"ssid\":\"%s\",\"bssid\":\"%s\",\"ch\":%u,\"rssi\":%d,\"selected\":%s}",
            i, NeuralCore::escapeJson(ap.essid).c_str(),
            NeuralCore::macToStr(ap.bssid).c_str(),
            (unsigned)ap.channel, (int)ap.rssi, ap.selected ? "true" : "false"
          );
        }
        Serial.println(F("]}"));
      }
      else if (bt_sw != -1) {
        Serial.print(F("@MARAUDER:{\"protocol\":1,\"command\":\"list\",\"kind\":\"ble\",\"status\":\"success\",\"items\":["));
        for (int i = 0; i < ble_devices->size(); i++) {
          BleDevice d = ble_devices->get(i);
          if (i > 0) Serial.print(',');
          Serial.printf(
            "{\"index\":%d,\"mac\":\"%s\",\"rssi\":%d,\"name\":\"%s\",\"type\":\"%s\"}",
            i, NeuralCore::macToStr(d.mac).c_str(), (int)d.rssi,
            NeuralCore::escapeJson(d.name).c_str(),
            NeuralCore::escapeJson(d.device_type).c_str()
          );
        }
        Serial.println(F("]}"));
      }
      else if (pr_sw != -1) {
        Serial.print(F("@MARAUDER:{\"protocol\":1,\"command\":\"list\",\"kind\":\"probe\",\"status\":\"success\",\"items\":["));
        for (int i = 0; i < probe_req_ssids->size(); i++) {
          ProbeReqSsid p = probe_req_ssids->get(i);
          if (i > 0) Serial.print(',');
          Serial.printf("{\"index\":%d,\"ssid\":\"%s\",\"requests\":%d}",
                        i, NeuralCore::escapeJson(p.essid).c_str(), (int)p.requests);
        }
        Serial.println(F("]}"));
      }
      else if (cl_sw != -1) {
        Serial.print(F("@MARAUDER:{\"protocol\":1,\"command\":\"list\",\"kind\":\"sta\",\"status\":\"success\",\"items\":["));
        bool first = true;
        for (int x = 0; x < access_points->size(); x++) {
          AccessPoint ap = access_points->get(x);
          for (int i = 0; i < ap.stations->size(); i++) {
            int si = ap.stations->get(i);
            Station st = stations->get(si);
            if (!first) Serial.print(',');
            first = false;
            Serial.printf(
              "{\"index\":%d,\"mac\":\"%s\",\"ap_index\":%d,\"ap_ssid\":\"%s\",\"selected\":%s}",
              si, NeuralCore::macToStr(st.mac).c_str(), x,
              NeuralCore::escapeJson(ap.essid).c_str(),
              st.selected ? "true" : "false"
            );
          }
        }
        Serial.println(F("]}"));
      }
      else if (at_sw != -1) {
        Serial.print(F("@MARAUDER:{\"protocol\":1,\"command\":\"list\",\"kind\":\"airtag\",\"status\":\"success\",\"items\":["));
        for (int i = 0; i < airtags->size(); i++) {
          AirTag a = airtags->get(i);
          if (i > 0) Serial.print(',');
          Serial.printf("{\"index\":%d,\"mac\":\"%s\",\"rssi\":%d}",
                        i, NeuralCore::escapeJson(a.mac).c_str(), (int)a.rssi);
        }
        Serial.println(F("]}"));
      }
      else if (fl_sw != -1) {
        Serial.print(F("@MARAUDER:{\"protocol\":1,\"command\":\"list\",\"kind\":\"flipper\",\"status\":\"success\",\"items\":["));
        for (int i = 0; i < flippers->size(); i++) {
          Flipper f = flippers->get(i);
          if (i > 0) Serial.print(',');
          Serial.printf("{\"index\":%d,\"mac\":\"%s\",\"name\":\"%s\",\"rssi\":%d}",
                        i, NeuralCore::escapeJson(f.mac).c_str(),
                        NeuralCore::escapeJson(f.name).c_str(), (int)f.rssi);
        }
        Serial.println(F("]}"));
      }
      else {
        Serial.println(F("@MARAUDER:{\"protocol\":1,\"command\":\"list\",\"status\":\"error\",\"code\":\"UNSUPPORTED_KIND\"}"));
      }
    }
    // List APs
    else if (ap_sw != -1) {
      for (int i = 0; i < access_points->size(); i++) {
        AccessPoint access_point = access_points->get(i);
        if (access_point.selected) {
          Serial.println("[" + (String)i + "][CH:" + (String)access_point.channel + "] " + access_point.essid + " " + (String)access_point.rssi + " (selected)");
          count_selected += 1;
        } 
        else
          Serial.println("[" + (String)i + "][CH:" + (String)access_point.channel + "] " + access_point.essid + " " + (String)access_point.rssi);
      }
      this->showCounts(count_selected);
    }
    else if (bt_sw != -1) {
      for (int i = 0; i < ble_devices->size(); i++) {
        BleDevice ble_device = ble_devices->get(i);
        Serial.println("[" + (String)i + "][RSSI:" + (String)ble_device.rssi + "] " + ble_device.name);
      }
    }
    else if (fl_sw != -1) {
      for (int i = 0; i < flippers->size(); i++) {
        Serial.println("[" + (String)i + "]MAC: " + flippers->get(i).mac + " " + flippers->get(i).name);
      }
    }
    else if (pn_sw != -1) {
      for (size_t i = 0; i < wifi_scan_obj.getPineScanCount(); i++)
        Serial.println("[" + (String)i + "] " + wifi_scan_obj.getPineScanLabel(i));
    }
    else if (ms_sw != -1) {
      for (size_t i = 0; i < wifi_scan_obj.getMultiSSIDCount(); i++)
        Serial.println("[" + (String)i + "] " + wifi_scan_obj.getMultiSSIDLabel(i));
    }
    // List IPs
    else if (ip_sw != -1) {
      for (int i = 0; i < ipList->size(); i++) {
        Serial.println("[" + (String)i + "] " + ipList->get(i).toString());
      }
    }
    // List Probes
    else if (pr_sw != -1) {
      for (int i = 0; i < probe_req_ssids->size(); i++) {
        Serial.println("[" + (String)i + "] " + probe_req_ssids->get(i).essid);
      }
    }
    // List SSIDs
    else if (ss_sw != -1) {
      for (int i = 0; i < ssids->size(); i++) {
        if (ssids->get(i).selected) {
          Serial.println("[" + (String)i + "] " + ssids->get(i).essid + " (selected)");
          count_selected += 1;
        } 
        else
          Serial.println("[" + (String)i + "] " + ssids->get(i).essid);
      }
      this->showCounts(count_selected);
    }
    // List Stations
    else if (cl_sw != -1) {
      char sta_mac[] = "00:00:00:00:00:00";
      for (int x = 0; x < access_points->size(); x++) {
        AccessPoint access_point = access_points->get(x);
        Serial.println("[" + (String)x + "] " + access_point.essid + " " + (String)access_point.rssi + ":");
        for (int i = 0; i < access_point.stations->size(); i++) {
          Station station = stations->get(access_point.stations->get(i));
          wifi_scan_obj.getMAC(sta_mac, station.mac, 0);
          if (station.selected) {
            Serial.print("  [" + (String)access_point.stations->get(i) + "] ");
            Serial.print(sta_mac);
            Serial.println(F(" (selected)"));
            count_selected += 1;
          }
          else {
            Serial.print("  [" + (String)access_point.stations->get(i) + "] ");
            Serial.println(sta_mac);
          }
        }
      }
      this->showCounts(count_selected);
    }
    // List airtags
    else if (at_sw != -1) {
      for (int i = 0; i < airtags->size(); i++) {
        Serial.println("[" + (String)i + "]MAC: " + airtags->get(i).mac);
      }
    }
  }
  else if (cmd_args.get(0) == INFO_CMD) {
    int ap_sw = this->argSearch(&cmd_args, "-a");

    if (ap_sw != -1) {
      int filter_ap = cmd_args.get(ap_sw + 1).toInt();
      wifi_scan_obj.RunAPInfo(filter_ap, false);
    }
    else {
      wifi_scan_obj.currentScanMode = SHOW_INFO;
      #ifdef HAS_SCREEN
        menu_function_obj.changeMenu(&menu_function_obj.infoMenu);
      #endif
      wifi_scan_obj.RunInfo();
    }
  }
  else if (cmd_args.get(0) == JOIN_CMD) {
    int ap_sw = this->argSearch(&cmd_args, "-a");
    int pw_sw = this->argSearch(&cmd_args, "-p");
    int s_sw  = this->argSearch(&cmd_args, "-s");

    if ((ap_sw != -1) && (pw_sw != -1)) {
      int index = cmd_args.get(ap_sw + 1).toInt();
      String password = cmd_args.get(pw_sw + 1);
      AccessPoint access_point = access_points->get(index);
      Serial.println("Using SSID: " + (String)access_point.essid);
      //wifi_scan_obj.currentScanMode = LV_JOIN_WIFI;
      //wifi_scan_obj.StartScan(LV_JOIN_WIFI, TFT_YELLOW); 
      wifi_scan_obj.joinWiFi(access_point.essid, password, false);
      #ifdef HAS_SCREEN
        #ifdef HAS_MINI_KB
          menu_function_obj.changeMenu(menu_function_obj.current_menu);
        #endif
      #endif
    }
    else if (s_sw != -1) {
      if (settings_obj.getSavedWifiCount() > 0) {
        wifi_scan_obj.joinSavedWiFi(false);
        #ifdef HAS_SCREEN
          menu_function_obj.changeMenu(menu_function_obj.current_menu);
        #endif
      }
      else {
        Serial.println(F("There are no saved WiFi credentials"));
      }
    }
    else {
      Serial.println(F("You did not provide the proper args"));
      return;
    }
  }
  // Select access points or stations
  else if (cmd_args.get(0) == SEL_CMD) {
    // Get switches
    int ap_sw = this->argSearch(&cmd_args, "-a");
    int ss_sw = this->argSearch(&cmd_args, "-s");
    int cl_sw = this->argSearch(&cmd_args, "-c");
    int filter_sw = this->argSearch(&cmd_args, "-f");

    count_selected = 0;
    int count_unselected = 0;
    // select Access points
    if (ap_sw != -1) {

      // If the filters parameter was specified
      if (filter_sw != -1) {
        String filter_ap = cmd_args.get(filter_sw + 1);
        this->filterAccessPoints(filter_ap);
      } else {
        // Get list of indices
        LinkedList<String> ap_index = this->parseCommand(cmd_args.get(ap_sw + 1), ",");

        // Select ALL APs
        if (cmd_args.get(ap_sw + 1) == "all") {
          for (int i = 0; i < access_points->size(); i++) {
            AccessPoint access_point = access_points->get(i);
            if (access_point.selected) {
              // Unselect "selected" ap
              AccessPoint new_ap = access_point;
              new_ap.selected = false;
              access_points->set(i, new_ap);
              count_unselected += 1;
            }
            else {
              // Select "unselected" ap
              AccessPoint new_ap = access_point;
              new_ap.selected = true;
              access_points->set(i, new_ap);
              count_selected += 1;
            }
          }
          this->showCounts(count_selected, count_unselected);
        }
        // Select specific APs
        else {
          // Mark APs as selected
          for (int i = 0; i < ap_index.size(); i++) {
            int index = ap_index.get(i).toInt();
            AccessPoint access_point = access_points->get(index);
            if (!this->inRange(access_points->size(), index)) {
              Serial.print(F("Index not in range: "));
              Serial.println(index);
              continue;
            }
            if (access_point.selected) {
              // Unselect "selected" ap
              AccessPoint new_ap = access_point;
              new_ap.selected = false;
              access_points->set(index, new_ap);
              count_unselected += 1;
            }
            else {
              // Select "unselected" ap
              AccessPoint new_ap = access_point;
              new_ap.selected = true;
              access_points->set(index, new_ap);
              count_selected += 1;
            }
          }
          this->showCounts(count_selected, count_unselected);
        }
      }
    }
    else if (cl_sw != -1) {
      LinkedList<String> sta_index = this->parseCommand(cmd_args.get(cl_sw + 1), ",");
      
      // Select all Stations
      if (cmd_args.get(cl_sw + 1) == "all") {
        for (int i = 0; i < stations->size(); i++) {
          Station station = stations->get(i);
          if (station.selected) {
            wifi_scan_obj.setStationSelected(i, false);
            count_unselected += 1;
          }
          else {
            wifi_scan_obj.setStationSelected(i, true);
            count_selected += 1;
          }
        }
        this->showCounts(count_selected, count_unselected);
      }
      // Select specific Stations
      else {
        // Mark Stations as selected
        for (int i = 0; i < sta_index.size(); i++) {
          int index = sta_index.get(i).toInt();
          if (!this->inRange(stations->size(), index)) {
            Serial.print(F("Index not in range: "));
            Serial.println(index);
            continue;
          }
          Station station = stations->get(index);
          if (station.selected) {
            wifi_scan_obj.setStationSelected(index, false);
            count_unselected += 1;
          }
          else {
            wifi_scan_obj.setStationSelected(index, true);
            count_selected += 1;
          }
        }
        this->showCounts(count_selected, count_unselected);
      }
    }
    // select ssids
    else if (ss_sw != -1) {
      // Get list of indices
      LinkedList<String> ss_index = this->parseCommand(cmd_args.get(ss_sw + 1), ",");

      // Select ALL SSIDs
      if (cmd_args.get(ss_sw + 1) == "all") {
        for (int i = 0; i < ssids->size(); i++) {
          if (ssids->get(i).selected) {
            ssid new_ssid = ssids->get(i);
            new_ssid.selected = false;
            ssids->set(i, new_ssid);
            count_unselected += 1;
          }
          else {
            ssid new_ssid = ssids->get(i);
            new_ssid.selected = true;
            ssids->set(i, new_ssid);
            count_selected += 1;
          }
        }
      }
      else {
      // Mark SSIDs as selected
        for (int i = 0; i < ss_index.size(); i++) {
          int index = ss_index.get(i).toInt();
          if (!this->inRange(ssids->size(), index)) {
            Serial.print(F("Index not in range: "));
            Serial.println(index);
            continue;
          }
          if (ssids->get(index).selected) {
            ssid new_ssid = ssids->get(index);
            new_ssid.selected = false;
            ssids->set(index, new_ssid);
            count_unselected += 1;
          }
          else {
            ssid new_ssid = ssids->get(index);
            new_ssid.selected = true;
            ssids->set(index, new_ssid);
            count_selected += 1;
          }
        }
      }
      this->showCounts(count_selected, count_unselected);
    }
  }
  else if (cmd_args.get(0) == SAVE_CMD) {
    int ap_sw = this->argSearch(&cmd_args, "-a");
    int st_sw = this->argSearch(&cmd_args, "-s");

    if (ap_sw != -1) {
      #ifdef HAS_SCREEN
        menu_function_obj.changeMenu(&menu_function_obj.saveAPsMenu);
      #endif
      wifi_scan_obj.RunSaveAPList(true);
    }
    else if (st_sw != -1) {
      #ifdef HAS_SCREEN
        menu_function_obj.changeMenu(&menu_function_obj.saveSSIDsMenu);
      #endif
      wifi_scan_obj.RunSaveSSIDList(true);
    }
  }
  else if (cmd_args.get(0) == LOAD_CMD) {
    int ap_sw = this->argSearch(&cmd_args, "-a");
    int st_sw = this->argSearch(&cmd_args, "-s");

    if (ap_sw != -1) {
      #ifdef HAS_SCREEN
        menu_function_obj.changeMenu(&menu_function_obj.loadAPsMenu);
      #endif
      wifi_scan_obj.RunLoadAPList();
    }
    else if (st_sw != -1) {
      #ifdef HAS_SCREEN
        menu_function_obj.changeMenu(&menu_function_obj.loadSSIDsMenu);
      #endif
      wifi_scan_obj.RunLoadSSIDList();
    }
  }

  // Add AP or station manually
  else if (cmd_args.get(0) == ADD_CMD) {
    int ap_sw = this->argSearch(&cmd_args, "-a");
    int sta_sw = this->argSearch(&cmd_args, "-c");
    int bssid_sw = this->argSearch(&cmd_args, "-b");

    if (ap_sw != -1) {
      // add -a -b <mac> [-ch <channel>] [-e <ssid>]
      if (bssid_sw == -1 || !this->checkValueExists(&cmd_args, bssid_sw)) {
        Serial.println(F("BSSID required: add -a -b <mac>"));
        return;
      }

      String mac_str = cmd_args.get(bssid_sw + 1);
      uint8_t mac[6];
      if (sscanf(mac_str.c_str(), "%2hhx:%2hhx:%2hhx:%2hhx:%2hhx:%2hhx",
             &mac[0], &mac[1], &mac[2], &mac[3], &mac[4], &mac[5]) != 6) {
        Serial.println(F("Format must be XX:XX:XX:XX:XX:XX"));
        return;
      }

      // Duplicate check
      for (int i = 0; i < access_points->size(); i++) {
        AccessPoint access_point = access_points->get(i);
        bool match = true;
        for (int x = 0; x < 6; x++) {
          if (mac[x] != access_point.bssid[x]) {
            match = false;
            break;
          }
        }
        if (match) {
          Serial.print(F("AP already exists at ["));
          Serial.print(i);
          Serial.print(F("]: "));
          Serial.println(access_point.essid);
          return;
        }
      }

      int ch_sw = this->argSearch(&cmd_args, "-ch");
      uint8_t channel = 1;
      if (ch_sw != -1 && this->checkValueExists(&cmd_args, ch_sw))
        channel = cmd_args.get(ch_sw + 1).toInt();

      int essid_sw = this->argSearch(&cmd_args, "-e");
      String essid = mac_str;
      if (essid_sw != -1 && this->checkValueExists(&cmd_args, essid_sw))
        essid = cmd_args.get(essid_sw + 1);

      if (!marauder::RuntimeMemoryGuard::instance().allow(
              sizeof(AccessPoint) + sizeof(LinkedList<uint16_t>) + 128)) {
        Serial.println(F("Memory pressure: AP not added"));
        return;
      }
      AccessPoint ap;
      ap.essid = essid;
      ap.channel = channel;
      memcpy(ap.bssid, mac, 6);
      ap.selected = true;
      ap.stations = new LinkedList<uint16_t>();
      ap.beacon[0] = 0;
      ap.beacon[1] = 0;
      ap.rssi = -127;
      ap.packets = 0;
      ap.sec = 0;
      ap.wps = false;
      ap.man = "";
      ap.has_msg_1 = false;
      ap.has_msg_2 = false;
      ap.has_msg_3 = false;
      ap.has_msg_4 = false;

      if (!marauder::memoryGuardedAdd(access_points, ap)) {
        delete ap.stations;
        Serial.println(F("Memory pressure: AP not added"));
        return;
      }

      Serial.print(F("Added AP ["));
      Serial.print(access_points->size() - 1);
      Serial.print(F("][CH:"));
      Serial.print(channel);
      Serial.print(F("] "));
      Serial.print(essid);
      Serial.println(F(" (selected)"));
    }
    else if (sta_sw != -1) {
      // add -c -b <mac> -ap <ap_index>
      if (bssid_sw == -1 || !this->checkValueExists(&cmd_args, bssid_sw)) {
        Serial.println(F("MAC required: add -c -b <mac> -ap <index>"));
        return;
      }

      int ap_idx_sw = this->argSearch(&cmd_args, "-ap");
      if (ap_idx_sw == -1 || !this->checkValueExists(&cmd_args, ap_idx_sw)) {
        Serial.println(F("AP index required: add -c -b <mac> -ap <index>"));
        return;
      }

      int ap_index = cmd_args.get(ap_idx_sw + 1).toInt();
      if (!this->inRange(access_points->size(), ap_index)) {
        Serial.print(F("AP index not in range: "));
        Serial.println(ap_index);
        return;
      }

      String mac_str = cmd_args.get(bssid_sw + 1);
      uint8_t mac[6];
      if (sscanf(mac_str.c_str(), "%2hhx:%2hhx:%2hhx:%2hhx:%2hhx:%2hhx",
             &mac[0], &mac[1], &mac[2], &mac[3], &mac[4], &mac[5]) != 6) {
        Serial.println(F("Invalid MAC address format: use XX:XX:XX:XX:XX:XX"));
        return;
      }

      // Duplicate check
      for (int i = 0; i < stations->size(); i++) {
        bool match = true;
        for (int x = 0; x < 6; x++) {
          if (mac[x] != stations->get(i).mac[x]) {
            match = false;
            break;
          }
        }
        if (match) {
          Serial.print(F("Station already exists at ["));
          Serial.print(i);
          Serial.println(F("]"));
          return;
        }
      }

      Station sta;
      memcpy(sta.mac, mac, 6);
      sta.selected = true;
      sta.packets = 0;
      sta.ap = ap_index;

      if (!marauder::memoryGuardedAdd(stations, sta)) {
        Serial.println(F("Memory pressure: station not added"));
        return;
      }

      // Link station to AP
      AccessPoint ap = access_points->get(ap_index);
      if (!marauder::memoryGuardedAdd(ap.stations, stations->size() - 1)) {
        stations->pop();
        Serial.println(F("Memory pressure: station not added"));
        return;
      }
      access_points->set(ap_index, ap);

      Serial.print(F("Added station ["));
      Serial.print(stations->size() - 1);
      Serial.print(F("] -> AP ["));
      Serial.print(ap_index);
      Serial.print(F("] "));
      Serial.print(ap.essid);
      Serial.println(F(" (selected)"));
    }
    else {
      Serial.println(F("Usage: add -a -b <mac> or add -c -b <mac> -ap <index>"));
    }
  }

  // SSID stuff
  else if (cmd_args.get(0) == SSID_CMD) {
    int add_sw = this->argSearch(&cmd_args, "-a");
    int gen_sw = this->argSearch(&cmd_args, "-g");
    int spc_sw = this->argSearch(&cmd_args, "-n");
    int rem_sw = this->argSearch(&cmd_args, "-r");

    // Add ssid
    if (add_sw != -1) {
      // Generate random
      if (gen_sw != -1) {
        int gen_count = cmd_args.get(gen_sw + 1).toInt();
        wifi_scan_obj.generateSSIDs(gen_count);
      }
      // Add specific
      else if (spc_sw != -1) {
        String essid = cmd_args.get(spc_sw + 1);
        wifi_scan_obj.addSSID(essid);
      }
      else {
        Serial.println(F("You did not specify how to add SSIDs"));
      }
    }
    // Remove SSID
    else if (rem_sw != -1) {
      int index = cmd_args.get(rem_sw + 1).toInt();
      if (!this->inRange(ssids->size(), index)) {
        Serial.print(F("Index not in range: "));
        Serial.println(index);
        return;
      }
      ssids->remove(index);
    }
    else {
      Serial.println(F("You did not specify whether to add or remove SSIDs"));
      return;
    }
  }
}
