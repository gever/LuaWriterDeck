idf_component_register(
    SRCS "src/storage_fs.c"
    INCLUDE_DIRS "include"
    EMBED_FILES "../../test/Frankenstein.txt"
    REQUIRES joltwallet__littlefs
)
