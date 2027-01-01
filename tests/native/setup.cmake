# Copies the packages, because building them writes into their directories. What
# was built stays there, so that the next time is faster
file(GLOB old ${OUTPUT}/*.jz)
if(old)
  file(REMOVE ${old})
endif()
file(COPY ${SOURCE}/ DESTINATION ${OUTPUT})
