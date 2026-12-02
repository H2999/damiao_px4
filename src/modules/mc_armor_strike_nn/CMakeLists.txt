px4_add_module(
	MODULE modules__mc_armor_strike_nn
	MAIN mc_armor_strike_nn
	SRCS
		McArmorStrikeNN.cpp
		McArmorStrikeNN.hpp
		ArmorStrikePolicy.hpp
		armor_strike_weights.hpp
	DEPENDS
		px4_work_queue
		mathlib
)
