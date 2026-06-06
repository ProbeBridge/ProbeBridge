# ESP32-P4 Official Materials Download Manifest

Date: 2026-06-06

Download directory: `downloads/ESP32-P4/official_materials`

## Valid downloaded files

| Category | File | Source URL | Notes |
| --- | --- | --- | --- |
| Datasheet | `datasheet/esp32-p4_datasheet_en.pdf` | https://documentation.espressif.com/esp32-p4_datasheet_en.pdf | ESP32-P4 Series Datasheet, pre-release v0.6 |
| Datasheet | `datasheet/esp32-p4-chip-revision-v1.3_datasheet_en.pdf` | https://documentation.espressif.com/esp32-p4-chip-revision-v1.3_datasheet_en.pdf | ESP32-P4 chip revision v1.3 datasheet, v1.1 |
| Technical reference manual | `reference_manual/esp32-p4_technical_reference_manual_en.pdf` | https://documentation.espressif.com/esp32-p4_technical_reference_manual_en.pdf | ESP32-P4 TRM, pre-release v0.5 |
| Hardware design | `hardware_design/esp-hardware-design-guidelines-en-master-esp32p4.pdf` | https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32p4/esp-hardware-design-guidelines-en-master-esp32p4.pdf | ESP32-P4 Hardware Design Guidelines, release master, 2026-04-15 |
| Errata | `errata/esp-chip-errata-en-master-esp32p4.pdf` | https://docs.espressif.com/projects/esp-chip-errata/en/latest/esp32p4/esp-chip-errata-en-master-esp32p4.pdf | ESP32-P4 Series SoC Errata, v1.2 |
| Chip revision guide | `pcn/esp32-p4-chip-revision-v3.x_user_guide_en.pdf` | https://documentation.espressif.com/esp32-p4-chip-revision-v3.x_user_guide_en.pdf | ESP32-P4 chip revision v3.x user guide, v1.0 |
| PCN | `pcn/PCN202600801_ESP32-P4_Chip_Revision_v3.2_Upgrade.pdf` | https://documentation.espressif.com/PCN202600801_ESP32-P4_Chip_Revision_v3.2_Upgrade_Chip_Revision_v1.3_Demand_Collection_and_EOL_Plan_Description.pdf | ESP32-P4 v3.2 upgrade / v1.3 EOL plan, PCN202600801 |
| Dev kit | `devkit/esp-dev-kits-en-master-esp32p4.pdf` | https://documentation.espressif.com/esp-dev-kits/en/latest/esp32p4/esp-dev-kits-en-master-esp32p4.pdf | ESP32-P4 / ESP32-P4X dev-kit documentation, release master, 2026-06-01 |
| Dev kit related | `devkit/related/1.0K-GT-15PB_specification.pdf` | https://dl.espressif.com/dl/schematics/1.0K-GT-15PB_specification.pdf | Connector specification linked by official dev-kit page |
| Dev kit related | `devkit/related/camera_datasheet.pdf` | https://dl.espressif.com/dl/schematics/camera_datasheet.pdf | Camera datasheet linked by official dev-kit page |
| Dev kit related | `devkit/related/display_datasheet.pdf` | https://dl.espressif.com/dl/schematics/display_datasheet.pdf | Display datasheet linked by official dev-kit page |
| Dev kit related | `devkit/related/display_driver_chip_EK73217BCGA_datasheet.pdf` | https://dl.espressif.com/dl/schematics/display_driver_chip_EK73217BCGA_datasheet.pdf | Display driver datasheet linked by official dev-kit page |
| Dev kit related | `devkit/related/display_driver_chip_EK79007AD_datasheet.pdf` | https://dl.espressif.com/dl/schematics/display_driver_chip_EK79007AD_datasheet.pdf | Display driver datasheet linked by official dev-kit page |
| Dev kit related | `devkit/related/esp32-p4-function-ev-board-lcd-subboard-schematics.pdf` | https://dl.espressif.com/dl/schematics/esp32-p4-function-ev-board-lcd-subboard-schematics.pdf | LCD adapter board schematic |
| Dev kit related | `devkit/related/esp32-p4-function-ev-board-lcd-subboard-pcb-layout.pdf` | https://dl.espressif.com/dl/schematics/esp32-p4-function-ev-board-lcd-subboard-pcb-layout.pdf | LCD adapter board PCB layout |
| Dev kit related | `devkit/related/esp32-p4-function-ev-board-camera-subboard-schematics.pdf` | https://dl.espressif.com/dl/schematics/esp32-p4-function-ev-board-camera-subboard-schematics.pdf | Camera adapter board schematic |
| Dev kit related | `devkit/related/esp32-p4-function-ev-board-camera-subboard-pcb-layout.pdf` | https://dl.espressif.com/dl/schematics/esp32-p4-function-ev-board-camera-subboard-pcb-layout.pdf | Camera adapter board PCB layout |

## Invalid or unavailable files

| File | Status | Reason |
| --- | --- | --- |
| `errata/esp32p4-errata-en-master.pdf` | Invalid | Initial guessed URL returned a tiny placeholder/error file. Use `errata/esp-chip-errata-en-master-esp32p4.pdf` instead. |
| `pinout/ESP32-P4_Appendix_Consolidated_Pin_Overview.xlsx` | Invalid | Direct download returned an HTML CDP page, not a valid XLSX archive. Use datasheet pin tables until a valid file is manually exported from Espressif CDP. |
| `devkit/ESP32-P4X-Function-EV-Board-EN.zip` | Invalid | Official HTML links this as the reference design ZIP, but direct download returned an HTML CDP page, not a valid ZIP archive. |
| `devkit/esp32-p4x-function-ev-board-reference-design.zip` | Not downloaded | Guessed `dl.espressif.com` URL returned 404. |
| `devkit/esp32-p4x-eye-reference-design.zip` | Not downloaded | Guessed `dl.espressif.com` URL returned 404. |

## Web references used for locating materials

- ESP32-P4 hardware reference: https://docs.espressif.com/projects/esp-idf/en/stable/esp32p4/hw-reference/index.html
- ESP32-P4 datasheet HTML: https://documentation.espressif.com/esp32-p4_datasheet_en.html
- ESP32-P4 errata HTML: https://documentation.espressif.com/esp-chip-errata/en/latest/esp32p4/index.html
- ESP32-P4 hardware design guidelines: https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32p4/index.html
- ESP32-P4X Function EV Board guide: https://documentation.espressif.com/esp-dev-kits/en/latest/esp32p4/esp32-p4x-function-ev-board/user_guide.html
