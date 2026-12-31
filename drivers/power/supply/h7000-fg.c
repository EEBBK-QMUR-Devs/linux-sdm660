// SPDX-License-Identifier: GPL-2.0-only
/*
 * H7000 PM660 read-only telemetry, based on EEBBK-7.0 pmi8998_fg.c
 * Copyright (c) 2020, The Linux Foundation. All rights reserved.
 * Original authors: Caleb Connolly, Joel Selvaraj, Yassine Oudjana.
 * No writes to fuel gauge SRAM, charge thresholds, or USB current limits.
 */
#include <linux/interrupt.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/power_supply.h>
#include <linux/regmap.h>

struct h7000_fg {
	struct regmap *map;
	u32 base;
};

static enum power_supply_property h7000_props[] = {
	POWER_SUPPLY_PROP_PRESENT, POWER_SUPPLY_PROP_TECHNOLOGY,
	POWER_SUPPLY_PROP_STATUS, POWER_SUPPLY_PROP_CAPACITY,
	POWER_SUPPLY_PROP_CURRENT_NOW, POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_TEMP,
};

static int h7000_get(struct power_supply *psy, enum power_supply_property prop,
		     union power_supply_propval *out)
{
	struct h7000_fg *fg = power_supply_get_drvdata(psy);
	u8 data[2];
	u16 raw;
	u32 offset;
	int ret;

	switch (prop) {
	case POWER_SUPPLY_PROP_PRESENT:
		out->intval = 1; /* embedded battery */
		return 0;
	case POWER_SUPPLY_PROP_TECHNOLOGY:
		out->intval = POWER_SUPPLY_TECHNOLOGY_LION;
		return 0;
	case POWER_SUPPLY_PROP_CAPACITY:
		offset = 0x009;
		break;
	case POWER_SUPPLY_PROP_TEMP:
		offset = 0x150;
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		offset = 0x1a0;
		break;
	case POWER_SUPPLY_PROP_STATUS:
	case POWER_SUPPLY_PROP_CURRENT_NOW:
		offset = 0x1a2;
		break;
	default:
		return -EINVAL;
	}

	ret = regmap_bulk_read(fg->map, fg->base + offset, data, sizeof(data));
	if (ret)
		return ret;

	raw = data[0] | (data[1] << 8);
	switch (prop) {
	case POWER_SUPPLY_PROP_CAPACITY:
		out->intval = DIV_ROUND_CLOSEST(min(data[0], data[1]) * 100, 255);
		break;
	case POWER_SUPPLY_PROP_TEMP:
		out->intval = DIV_ROUND_CLOSEST((raw & 0x7ff) * 10, 4) - 2730;
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		out->intval = div_u64((u64)raw * 122070, 1000);
		break;
	case POWER_SUPPLY_PROP_CURRENT_NOW:
		out->intval = -div_s64((s64)(s16)raw * 488281, 1000);
		break;
	case POWER_SUPPLY_PROP_STATUS:
		/* PMIC current sense is negative when charging. */
		if ((s16)raw < 0)
			out->intval = POWER_SUPPLY_STATUS_CHARGING;
		else if (raw)
			out->intval = POWER_SUPPLY_STATUS_DISCHARGING;
		else
			out->intval = POWER_SUPPLY_STATUS_UNKNOWN;
		break;
	default:
		return -EINVAL;
	}
	return 0;
}

static const struct power_supply_desc h7000_desc = {
	.name = "h7000-battery",
	.type = POWER_SUPPLY_TYPE_BATTERY,
	.properties = h7000_props,
	.num_properties = ARRAY_SIZE(h7000_props),
	.get_property = h7000_get,
};

static irqreturn_t h7000_fg_irq(int irq, void *arg)
{
	power_supply_changed(arg);
	return IRQ_HANDLED;
}

static int h7000_fg_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct power_supply_config cfg = {};
	struct power_supply *psy;
	struct h7000_fg *fg;
	int irq, ret;

	fg = devm_kzalloc(dev, sizeof(*fg), GFP_KERNEL);
	if (!fg)
		return -ENOMEM;
	fg->map = dev_get_regmap(dev->parent, NULL);
	if (!fg->map)
		return -ENODEV;
	ret = of_property_read_u32(dev->of_node, "reg", &fg->base);
	if (ret)
		return ret;

	irq = platform_get_irq_byname(pdev, "soc-delta");
	if (irq < 0)
		return irq;
	cfg.drv_data = fg;
	cfg.fwnode = dev_fwnode(dev);
	psy = devm_power_supply_register(dev, &h7000_desc, &cfg);
	if (IS_ERR(psy))
		return PTR_ERR(psy);

	return devm_request_threaded_irq(dev, irq, NULL, h7000_fg_irq,
					  IRQF_ONESHOT, "h7000-soc", psy);
}

static const struct of_device_id h7000_fg_of_match[] = {
	{ .compatible = "eebbk,h7000-pm660-fg" },
	{}
};
MODULE_DEVICE_TABLE(of, h7000_fg_of_match);

static struct platform_driver h7000_fg_driver = {
	.probe = h7000_fg_probe,
	.driver = {
		.name = "h7000-fg",
		.of_match_table = h7000_fg_of_match,
	},
};
module_platform_driver(h7000_fg_driver);
MODULE_DESCRIPTION("H7000 read-only PM660 fuel gauge");
MODULE_LICENSE("GPL");
