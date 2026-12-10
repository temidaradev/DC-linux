// SPDX-License-Identifier: GPL-2.0
/*
 * OpenCores PWM Driver
 *
 * https://opencores.org/projects/ptc
 *
 * Copyright (C) 2018-2023 StarFive Technology Co., Ltd.
 *
 * Ported from the StarFive/DeepComputing 6.6 kernel. The JH7110 device tree
 * describes one node per channel, so each node is a single-channel chip. All
 * channels share one APB clock and one reset line.
 *
 * Limitations:
 * - The hardware only does inverted polarity.
 * - The minimum period / duty_cycle is one pwm_apb clock cycle.
 * - The maximum period / duty_cycle is U32_MAX pwm_apb clock cycles.
 */

#include <linux/clk.h>
#include <linux/io.h>
#include <linux/math64.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/pwm.h>
#include <linux/reset.h>

#define OCPWM_HRC		0x4
#define OCPWM_LRC		0x8
#define OCPWM_CTRL		0xc

#define OCPWM_CTRL_EN		BIT(0)
#define OCPWM_CTRL_OE		BIT(3)

struct ocores_pwm {
	void __iomem *regs;
	unsigned long clk_rate;
};

static int ocores_pwm_get_state(struct pwm_chip *chip, struct pwm_device *pwm,
				struct pwm_state *state)
{
	struct ocores_pwm *ddata = pwmchip_get_drvdata(chip);
	u32 period = readl(ddata->regs + OCPWM_LRC);
	u32 duty = readl(ddata->regs + OCPWM_HRC);
	u32 ctrl = readl(ddata->regs + OCPWM_CTRL);

	state->period = DIV64_U64_ROUND_UP((u64)period * NSEC_PER_SEC, ddata->clk_rate);
	state->duty_cycle = DIV64_U64_ROUND_UP((u64)duty * NSEC_PER_SEC, ddata->clk_rate);
	state->polarity = PWM_POLARITY_INVERSED;
	state->enabled = !!(ctrl & OCPWM_CTRL_EN);

	return 0;
}

static int ocores_pwm_apply(struct pwm_chip *chip, struct pwm_device *pwm,
			    const struct pwm_state *state)
{
	struct ocores_pwm *ddata = pwmchip_get_drvdata(chip);
	u64 period, duty;

	if (state->polarity != PWM_POLARITY_INVERSED)
		return -EINVAL;

	period = mul_u64_u64_div_u64(state->period, ddata->clk_rate, NSEC_PER_SEC);
	duty = mul_u64_u64_div_u64(state->duty_cycle, ddata->clk_rate, NSEC_PER_SEC);
	if (period > U32_MAX || duty > U32_MAX)
		return -EINVAL;

	writel(0, ddata->regs + OCPWM_CTRL);
	writel(period, ddata->regs + OCPWM_LRC);
	writel(duty, ddata->regs + OCPWM_HRC);

	if (state->enabled)
		writel(OCPWM_CTRL_EN | OCPWM_CTRL_OE, ddata->regs + OCPWM_CTRL);

	return 0;
}

static const struct pwm_ops ocores_pwm_ops = {
	.get_state	= ocores_pwm_get_state,
	.apply		= ocores_pwm_apply,
};

static const struct of_device_id ocores_pwm_of_match[] = {
	{ .compatible = "opencores,pwm-v1" },
	{ .compatible = "starfive,jh7110-pwm" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, ocores_pwm_of_match);

static void ocores_pwm_reset_assert(void *data)
{
	reset_control_assert(data);
}

static int ocores_pwm_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct reset_control *rst;
	struct ocores_pwm *ddata;
	struct pwm_chip *chip;
	struct clk *clk;
	int ret;

	chip = devm_pwmchip_alloc(dev, 1, sizeof(*ddata));
	if (IS_ERR(chip))
		return PTR_ERR(chip);
	ddata = pwmchip_get_drvdata(chip);
	chip->ops = &ocores_pwm_ops;

	ddata->regs = devm_platform_ioremap_resource(pdev, 0);
	if (IS_ERR(ddata->regs))
		return dev_err_probe(dev, PTR_ERR(ddata->regs),
				     "Unable to map IO resources\n");

	clk = devm_clk_get_enabled(dev, NULL);
	if (IS_ERR(clk))
		return dev_err_probe(dev, PTR_ERR(clk), "Unable to get clock\n");

	rst = devm_reset_control_get_optional_shared(dev, NULL);
	if (IS_ERR(rst))
		return dev_err_probe(dev, PTR_ERR(rst), "Unable to get reset\n");

	ret = reset_control_deassert(rst);
	if (ret)
		return dev_err_probe(dev, ret, "Unable to deassert reset\n");

	ret = devm_add_action_or_reset(dev, ocores_pwm_reset_assert, rst);
	if (ret)
		return ret;

	ddata->clk_rate = clk_get_rate(clk);
	if (!ddata->clk_rate)
		return dev_err_probe(dev, -EINVAL, "Clock rate is zero\n");

	ret = devm_pwmchip_add(dev, chip);
	if (ret)
		return dev_err_probe(dev, ret, "Could not register PWM chip\n");

	return 0;
}

static struct platform_driver ocores_pwm_driver = {
	.probe = ocores_pwm_probe,
	.driver = {
		.name = "ocores-pwm",
		.of_match_table = ocores_pwm_of_match,
	},
};
module_platform_driver(ocores_pwm_driver);

MODULE_AUTHOR("Jieqin Chen");
MODULE_AUTHOR("Hal Feng <hal.feng@starfivetech.com>");
MODULE_DESCRIPTION("OpenCores PWM PTC driver");
MODULE_LICENSE("GPL");
