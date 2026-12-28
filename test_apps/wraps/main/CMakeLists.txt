# user comes last on purpose: a library that needs the wrappers after libtab5_board.a was searched.
idf_component_register(SRCS "main.c" PRIV_REQUIRES tab5_board user)
