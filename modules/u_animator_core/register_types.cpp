/**************************************************************************/
/*  register_types.cpp                                                    */
/**************************************************************************/
/* EXP-0078 fork module (not upstream).                                   */
/**************************************************************************/

#include "register_types.h"

#include "u_animator_core.h"

#include "core/object/class_db.h"

void initialize_u_animator_core_module(ModuleInitializationLevel p_level) {
	if (p_level != MODULE_INITIALIZATION_LEVEL_SCENE) {
		return;
	}
	GDREGISTER_CLASS(UAnimatorCore);
}

void uninitialize_u_animator_core_module(ModuleInitializationLevel p_level) {
}
