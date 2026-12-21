import esphome.codegen as cg
from esphome.components import display
import esphome.config_validation as cv
from esphome import pins
from esphome.const import CONF_ID

DEPENDENCIES = ["esp32"]

CONF_CLK_PIN = "clk_pin"
CONF_DATA_PIN = "data_pin"
CONF_CS_PIN = "cs_pin"
CONF_DC_PIN = "dc_pin"
CONF_RESET_PIN = "reset_pin"
CONF_BUSY_PIN = "busy_pin"
CONF_MAX_PARTIALS = "max_partials"
CONF_MAX_CHANGED_PERCENT = "max_changed_percent"
CONF_FULL_ON_BAND_CHANGE = "full_refresh_on_band_change"
CONF_DEEP_SLEEP = "deep_sleep"
CONF_REDRIVE_NEIGHBOURS = "redrive_neighbours"

e1002_calm_ns = cg.esphome_ns.namespace("e1002_calm")
E1002Calm = e1002_calm_ns.class_("E1002Calm", display.DisplayBuffer)

# The pins are driven by hand (the panel's data line is bidirectional, which ESPHome's SPI bus does not offer),
# so they are plain GPIO numbers and no `spi:` bus is used. Defaults are the reTerminal E1002's wiring.
CONFIG_SCHEMA = display.FULL_DISPLAY_SCHEMA.extend(
    {
        cv.GenerateID(): cv.declare_id(E1002Calm),
        cv.Optional(CONF_CLK_PIN, default=7): pins.internal_gpio_output_pin_number,
        cv.Optional(CONF_DATA_PIN, default=9): pins.internal_gpio_output_pin_number,
        cv.Optional(CONF_CS_PIN, default=10): pins.internal_gpio_output_pin_number,
        cv.Optional(CONF_DC_PIN, default=11): pins.internal_gpio_output_pin_number,
        cv.Optional(CONF_RESET_PIN, default=12): pins.internal_gpio_output_pin_number,
        cv.Optional(CONF_BUSY_PIN, default=13): pins.internal_gpio_input_pin_number,
        # Changed-pixels-only refreshes allowed between two normal full refreshes. 0 = always full;
        # "unlimited" = no automatic full refresh for this reason (full ones then come only from
        # request_full_refresh(), the first refresh after boot, a temperature band change if full_refresh_on_band_change is set, or a failed check).
        cv.Optional(CONF_MAX_PARTIALS, default=8): cv.Any(
            cv.one_of("unlimited", lower=True), cv.int_range(min=0, max=100000)
        ),
        # Above this share of changed pixels a normal full refresh is used.
        cv.Optional(CONF_MAX_CHANGED_PERCENT, default=40): cv.int_range(min=1, max=100),
        # true: the first refresh after the chip moved to another temperature band is a full one. false: calm
        # refreshes carry on across bands (every band used has its own tested table). With false a room that
        # sits on a band edge does not get a full refresh at each crossing.
        cv.Optional(CONF_FULL_ON_BAND_CHANGE, default=False): cv.boolean,
        # Put the controller into deep sleep after each refresh, as ESPHome's own driver does. BUSY reads low
        # in deep sleep, so the driver then waits a minute at boot before its first refresh.
        cv.Optional(CONF_DEEP_SLEEP, default=True): cv.boolean,
        # EXPERIMENT. true: in a calm refresh, unchanged pixels that touch a changed pixel are driven to their own
        # colour again, against the thin outlines that erased shapes leave behind. Those pixels flicker too.
        cv.Optional(CONF_REDRIVE_NEIGHBOURS, default=False): cv.boolean,
    }
).extend(cv.polling_component_schema("never"))


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await display.register_display(var, config)
    await display.add_writer(var, config)
    cg.add(
        var.set_pins(
            config[CONF_CLK_PIN],
            config[CONF_DATA_PIN],
            config[CONF_CS_PIN],
            config[CONF_DC_PIN],
            config[CONF_RESET_PIN],
            config[CONF_BUSY_PIN],
        )
    )
    max_partials = config[CONF_MAX_PARTIALS]
    cg.add(var.set_max_partials(0x7FFFFFFF if max_partials == "unlimited" else max_partials))
    cg.add(var.set_max_changed_percent(config[CONF_MAX_CHANGED_PERCENT]))
    cg.add(var.set_full_on_band_change(config[CONF_FULL_ON_BAND_CHANGE]))
    cg.add(var.set_deep_sleep(config[CONF_DEEP_SLEEP]))
    cg.add(var.set_redrive_neighbours(config[CONF_REDRIVE_NEIGHBOURS]))
