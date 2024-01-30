/*
 * ALSA SoC tac5x1x codec driver
 *
 * Author: Hieu Tran Dang <dangtranhieu2012@gmail.com>
 *
 * This package is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 *
 * THIS PACKAGE IS PROVIDED AS IS AND WITHOUT ANY EXPRESS OR
 * IMPLIED WARRANTIES, INCLUDING, WITHOUT LIMITATION, THE IMPLIED
 * WARRANTIES OF MERCHANTIBILITY AND FITNESS FOR A PARTICULAR PURPOSE.
 */
#include <linux/version.h>
#include <linux/module.h>
#include <linux/i2c.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <sound/soc.h>

#include "tac5x1x.h"

static int tac5x1x_i2c_probe(struct i2c_client *i2c)
{
	struct regmap *regmap;
	const struct i2c_device_id *id;
	struct regmap_config *config = &tac5x1x_regmap;

	id = i2c_match_id(tac5x1x_id, i2c);

	dev_dbg(&i2c->dev, "## %s: %s codec_type = %d\n", __func__,
		id->name, (int)id->driver_data);

	regmap = devm_regmap_init_i2c(i2c, config);

	if (i2c->dev.of_node) {
		const struct of_device_id *oid;

		oid = of_match_node(tac5x1x_of_match, i2c->dev.of_node);
		dev_set_drvdata(&i2c->dev, (void *)oid->data);
	} else {
		dev_set_drvdata(&i2c->dev, (void *)id->driver_data);
	}

	return tac5x1x_probe(&i2c->dev, regmap);
}


static void tac5x1x_i2c_remove(struct i2c_client *client)
{
	tac5x1x_remove(&client->dev);
}

static struct i2c_driver tac5x1x_i2c_driver = {
	.driver = {
		.name		= "tac5x1x-codec",
		.of_match_table	= of_match_ptr(tac5x1x_of_match),
	},
	.probe		= tac5x1x_i2c_probe,
	.remove		= tac5x1x_i2c_remove,
	.id_table	= tac5x1x_id,
};

module_i2c_driver(tac5x1x_i2c_driver);

MODULE_DESCRIPTION("ASoC tac5x1x codec driver");
MODULE_AUTHOR("Kevin Lu <kevin-lu@ti.com>");
MODULE_LICENSE("GPL");
