# Permanent restriktion för fil- och bibliotekssökning

- Avbryt omedelbart pågående breda rekursiva sökningar.
- Kör aldrig rekursiva sökningar med `rg`, `grep`, `find`, `du` eller motsvarande från `/home/puke`, `/home`, `/usr`, `/opt` eller `/`. Under `/home/puke` finns nätverksfilsystem och bind mounts till NAS. Sådana sökningar har tidigare orsakat allvarliga prestandaproblem.
- Begränsa rekursiva sökningar till `~/projects/meshcore-live-monitor` och specifika, identifierade källkodskataloger.
- Följ varken symboliska länkar eller monteringspunkter vid sökning. Använd till exempel `rg --one-file-system` inom tillåtna kataloger och kontrollera bind mounts i förväg.
- Använd `dpkg-query`, `pkg-config`, `command -v`, `apt-cache` och andra riktade uppslag för installerade bibliotek och verktyg.
- Om en fil eller ett bibliotek inte kan lokaliseras med riktade metoder, fråga användaren innan sökområdet utökas.
