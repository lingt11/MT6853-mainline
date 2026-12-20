/* SPDX-License-Identifier: GPL-2.0-only */
/* In scoped mode only the serialized V4L2 read path binds these drivers.
 * This releases the CAM power domain and the coherent buffer between reads.
 */
#include "session.h"
static bool scoped, bound;
module_param(scoped, bool, 0400);
static DEFINE_MUTEX(binding_lock);

int SESSION_FN(bool enable)
{
	int ret = 0;

	mutex_lock(&binding_lock);
	if (!scoped || enable == bound) {
		ret = -EBUSY;
	} else if (enable) {
		ret = platform_driver_register(&SESSION_DRIVER);
		if (!ret)
			bound = true;
	} else {
		platform_driver_unregister(&SESSION_DRIVER);
		bound = false;
	}
	mutex_unlock(&binding_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(SESSION_FN);

static int __init session_init(void)
{
	if (scoped)
		return 0;
	return platform_driver_register(&SESSION_DRIVER);
}
static void __exit session_exit(void)
{
	if (!scoped || bound)
		platform_driver_unregister(&SESSION_DRIVER);
}
module_init(session_init);
module_exit(session_exit);
