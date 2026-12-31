Java 21 modified to work with Windows Vista/XP. This build will work on unmodified Vista/XP and networking (specifically in Minecraft*) works now.

Example 64-bit build command:

```bash configure --with-target-bits=64 --with-toolchain-version=2017```

You can also download a pre-compiled release in the releases section.

fair notice: If you want to play Minecraft 1.21+, LWJGL 3.3.3 is incompatible with stock Vista by default. You can use a launcher like "Prism Launcher" to replace the OpenAL.dll with the one from LWJGL 3.3.1, or apply this Java argument to your current launcher:

```-Dorg.lwjgl.openal.libname=C:\YourFilePathWithTheOpenALFileGoesHere\OpenAL.dll```

Another thing, this is targeting unmodified Windows Vista. The Vista extended kernel could cause issues with this that would otherwise not happen on a stock Vista system.
Compatibility is not guaranteed with the extended kernel installed.

------------------------------------
*SPECIFIC INFORMATION TO XP

It requires SP2 or higher to run due to MSVC 2017 compiler.<br>
When compiling, you must use a UCRTBASE that is compatible with XP. I suggest using one from 10.0.10586.212 SDK.<br>

<br>

It's also worth mentioning that Minecraft 1.21 on XP is not stable due to LWJGL native DLLs breaking on XP.<br>
Older OpenAL alone is not enough on XP.<br>
There may be a workaround to get it launched (I was able to get it to work sometimes with ```-Dorg.lwjgl.system.allocator=system```) It is not stable.

------------------------------------

If you need to contact me for any reason, my Discord server is your best bet.

- **My website**: https://win-games.uk/
- **My Discord**: https://discord.gg/KMAq2mVaXp
- **My email**: windvd@win-games.uk
