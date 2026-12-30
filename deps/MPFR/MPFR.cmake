# LOCAL PROFILING BUILD ONLY: use Ubuntu's libmpfr (mpfr.org not reachable here)
add_custom_target(dep_MPFR
  COMMAND ${CMAKE_COMMAND} -E make_directory ${DESTDIR}/include ${DESTDIR}/lib
  COMMAND ${CMAKE_COMMAND} -E copy /usr/include/mpfr.h /usr/include/mpf2mpfr.h ${DESTDIR}/include/
  COMMAND ${CMAKE_COMMAND} -E copy /usr/lib/x86_64-linux-gnu/libmpfr.a ${DESTDIR}/lib/
  DEPENDS dep_GMP)
