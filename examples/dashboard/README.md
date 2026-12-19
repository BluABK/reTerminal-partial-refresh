# Dashboard example

A full page for the reTerminal E1002 with the `e1002_calm` driver. What it shows and why it is built the way
it is: [docs/page-design.md](../../docs/page-design.md).

![The page with made-up values](../../docs/img/dashboard-preview.png)

| File | What |
|---|---|
| `dashboard.yaml` | The ESPHome configuration with the page. Replace the `sensor.example_*` entities with your own. |
| `homeassistant/packages/yr.yaml` | Home Assistant package: weather from MET Norway (nowcast, forecast, warnings, air quality). **Set the User-Agent lines first.** |
| `homeassistant/packages/car_ice.yaml`, `homeassistant/custom_templates/car_ice.jinja` | Home Assistant package and model: chance of ice on a car parked outside. Untested rules of thumb. |

To use it:

1. Get the driver working with the small example first ([docs/recreate.md](../../docs/recreate.md),
   [docs/driver.md](../../docs/driver.md)). You need your own `e1002_tables.h`.
2. Copy the `homeassistant` files into Home Assistant's `/config`, add
   `homeassistant: packages: !include_dir_named packages` to `configuration.yaml`, set the User-Agent lines,
   restart Home Assistant, and check that the `sensor.yr_*` entities have values.
3. Put `dashboard.yaml`, `e1002_tables.h` and `components/e1002_calm` in one folder, replace the example
   entities, and flash.

The plants line reads one text entity, `sensor.example_plants`, in the form `Name:percent,Name:percent`
(at most six). Build it with a template sensor from your own soil moisture sensors.

`dashboard.yaml` sets `max_partials: unlimited` and `max_changed_percent: 100`, which means no automatic
full redraws. Read [docs/testing.md](../../docs/testing.md) before keeping that; the driver's defaults are
the careful choice.
