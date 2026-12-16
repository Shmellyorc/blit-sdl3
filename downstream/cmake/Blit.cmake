# Disable subsystems outside Blit's SDL contract using SDL's own options.
foreach(subsystem AUDIO RENDER CAMERA SENSOR TRAY)
    set(SDL_${subsystem} OFF CACHE BOOL "Disabled in the Blit profile" FORCE)
endforeach()
