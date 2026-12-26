/* SPDX-License-Identifier: GPL-2.0-only */
/* Only the serialized V4L2 read path binds these drivers.
 * This releases the CAM power domain and the coherent buffer between reads.
 */
#include "session.h"
static bool bound;
static DEFINE_MUTEX(binding_lock);

int SESSION_FN(bool enable)
{
	int ret = 0;

	mutex_lock(&binding_lock);
	if (enable == bound) {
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

static void __exit session_exit(void)
{
	if (bound)
		platform_driver_unregister(&SESSION_DRIVER);
}
module_exit(session_exit);
