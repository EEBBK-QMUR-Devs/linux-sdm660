// SPDX-License-Identifier: GPL-2.0-only
/* EEBBK S5: PM660L PWM4 drives an active-low brightness input. */
#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/gpio/consumer.h>
#include <linux/math.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/property.h>
#include <linux/pwm.h>
#include <linux/slab.h>

#define H7000_BL_MAX		4095U
#define H7000_LEGACY_PERIOD_NS	200000U
#define H7000_PWM_TICKS		512U

struct h7000_bl {
	struct pwm_device *pwm;
	struct gpio_desc *enable;
};

static int h7000_bl_apply(struct h7000_bl *bl, unsigned int brightness)
{
	struct pwm_state state;
	u32 legacy_ns, ticks;

	pwm_init_state(bl->pwm, &state);
	/*
	 * LPG only accepts normal polarity. Invert nonzero levels here.
	 * Full brightness is enabled with zero duty, blanking disables PWM.
	 */
	state.enabled = brightness != 0;
	if (state.enabled) {
		/* Match both integer truncations in the old MDSS and QPNP drivers. */
		legacy_ns = (H7000_BL_MAX - brightness) * H7000_LEGACY_PERIOD_NS /
			    H7000_BL_MAX;
		ticks = legacy_ns * H7000_PWM_TICKS / H7000_LEGACY_PERIOD_NS;
		/* Round up here because LPG rounds nanoseconds down to ticks. */
		state.duty_cycle = DIV_ROUND_UP_ULL(ticks * state.period, H7000_PWM_TICKS);
	}

	return pwm_apply_might_sleep(bl->pwm, &state);
}

static int h7000_bl_update(struct backlight_device *bd)
{
	return h7000_bl_apply(bl_get_data(bd), backlight_get_brightness(bd));
}

static const struct backlight_ops h7000_bl_ops = {
	.options = BL_CORE_SUSPENDRESUME,
	.update_status = h7000_bl_update,
};

static void h7000_bl_power_off(void *data)
{
	struct h7000_bl *bl = data;

	gpiod_set_value_cansleep(bl->enable, 0);
	h7000_bl_apply(bl, 0);
}

static int h7000_bl_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct backlight_properties props = {
		.type = BACKLIGHT_RAW,
		.scale = BACKLIGHT_SCALE_LINEAR,
		.max_brightness = H7000_BL_MAX,
		.power = BACKLIGHT_POWER_OFF,
	};
	struct backlight_device *bd;
	struct h7000_bl *bl;
	u32 level;
	int ret;

	ret = device_property_read_u32(dev, "default-brightness", &level);
	if (ret || level > H7000_BL_MAX)
		return dev_err_probe(dev, -EINVAL, "invalid default brightness\n");
	props.brightness = level;

	bl = devm_kzalloc(dev, sizeof(*bl), GFP_KERNEL);
	if (!bl)
		return -ENOMEM;

	bl->pwm = devm_pwm_get(dev, NULL);
	if (IS_ERR(bl->pwm))
		return dev_err_probe(dev, PTR_ERR(bl->pwm), "PWM4 unavailable\n");

	/* Match the board's enable sequence. Leave the KTZ8864 registers alone. */
	bl->enable = devm_gpiod_get(dev, "enable", GPIOD_OUT_HIGH);
	if (IS_ERR(bl->enable))
		return dev_err_probe(dev, PTR_ERR(bl->enable), "enable GPIO unavailable\n");

	ret = devm_add_action_or_reset(dev, h7000_bl_power_off, bl);
	if (ret)
		return ret;
	msleep(10);

	/* Keep the controller enabled. DRM owns blank/unblank via the phandle. */
	ret = h7000_bl_apply(bl, 0);
	if (ret)
		return dev_err_probe(dev, ret, "cannot blank PWM4\n");

	bd = devm_backlight_device_register(dev, "h7000", dev, bl,
					    &h7000_bl_ops, &props);
	if (IS_ERR(bd))
		return dev_err_probe(dev, PTR_ERR(bd), "cannot register backlight\n");

	platform_set_drvdata(pdev, bl);
	return 0;
}

static void h7000_bl_shutdown(struct platform_device *pdev)
{
	h7000_bl_power_off(platform_get_drvdata(pdev));
}

static const struct of_device_id h7000_bl_of_match[] = {
	{ .compatible = "eebbk,h7000-backlight" },
	{ }
};
MODULE_DEVICE_TABLE(of, h7000_bl_of_match);

static struct platform_driver h7000_bl_driver = {
	.probe = h7000_bl_probe,
	.shutdown = h7000_bl_shutdown,
	.driver = {
		.name = "h7000-backlight",
		.of_match_table = h7000_bl_of_match,
	},
};
module_platform_driver(h7000_bl_driver);

MODULE_DESCRIPTION("EEBBK H7000 active-low PWM backlight");
MODULE_LICENSE("GPL");
