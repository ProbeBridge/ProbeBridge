import re
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
BUS_SOURCE = ROOT / "dsi_components" / "esp_lcd" / "dsi" / \
    "esp_lcd_mipi_dsi_bus.c"
TX_SOURCE = ROOT / "main" / "hbprobe_dsi_tx.c"


class DsiLinkRecoverySourceTest(unittest.TestCase):
    def test_phy_wait_uses_deadline_and_at_least_one_tick_delay(self):
        source = BUS_SOURCE.read_text(encoding="utf-8")

        self.assertNotIn("vTaskDelay(pdMS_TO_TICKS(1))", source)
        self.assertEqual(source.count("vTaskDelay(1)"), 2)
        self.assertIn("xTaskGetTickCount() + ready_timeout_ticks", source)
        self.assertIn(
            "mipi_dsi_deadline_pending(ready_deadline, ready_timeout_ticks)",
            source,
        )

    def test_phy_shutdown_precedes_clock_disable(self):
        source = BUS_SOURCE.read_text(encoding="utf-8")
        delete = source[source.index("esp_err_t esp_lcd_del_dsi_bus"):]

        self.assertIn("if (bus->hal.host != NULL)", delete)
        self.assertLess(
            delete.index("mipi_dsi_hal_deinit(&bus->hal)"),
            delete.index("mipi_dsi_ll_enable_phy_pllref_clock(bus_id, false)"),
        )
        self.assertLess(
            delete.index("mipi_dsi_hal_deinit(&bus->hal)"),
            delete.index("mipi_dsi_ll_enable_bus_clock(bus_id, false)"),
        )

    def test_timeout_and_natural_entry_use_bounded_rebuild(self):
        source = TX_SOURCE.read_text(encoding="utf-8")

        attempts = re.search(
            r"#define\s+DSI_LINK_START_ATTEMPTS\s+(\d+)U", source
        )
        self.assertIsNotNone(attempts)
        self.assertEqual(int(attempts.group(1)), 3)
        self.assertRegex(
            source,
            r"retryable\s*=\s*natural_entry_failed\s*\|\|\s*"
            r"ret\s*==\s*ESP_ERR_TIMEOUT",
        )


if __name__ == "__main__":
    unittest.main()
