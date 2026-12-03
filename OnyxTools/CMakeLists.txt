# OnyxTools: importers, cookers, the pak writer and the exporter (docs/Architecture.md §3.1, D2, D6), on top of the
# engine; never linked by OnyxPlayer. Sources are globbed from Source/OnyxTools/<Area>/.
ox_add_library(OnyxTools STATIC
	SOURCE_DIRS Source/OnyxTools
	INCLUDE_ROOT Source
	PRECOMPILED_HEADER)

# stb_image decodes imported images, and OnyxStbRuntime's stb_truetype validates fonts at import (Arch §3.1).
target_link_libraries(OnyxTools
	PUBLIC
		Onyx
	PRIVATE
		OnyxStbImage
		OnyxStbRuntime)
