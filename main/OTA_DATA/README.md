# OTA Firmware Binary / Plik binarny aktualizacji OTA

---

## 🇬🇧 English

### About this file
This folder contains a **raw application firmware binary (`.bin`)** packed inside a **`.zip` archive**, prepared specifically for **Over-The-Air (OTA)** updates. 

> **Important:** You must **extract (unzip) the archive** to obtain the raw `.bin` file before uploading it!

It is intended for upgrading an already flashed device directly through its built-in web/device interface, without needing a USB cable or flashing tools.

### How to perform an OTA upgrade
1. **Unzip** the downloaded `.zip` archive on your computer or phone to extract the `.bin` file.
2. Upload the extracted `.bin` file directly from the project's user interface using TCP/IP via one of two connection methods:
   * **Via your local Wi-Fi Router:**
     * Connect the device and your computer/phone to the same local Wi-Fi network.
     * Open the device's IP address (assigned by your router) in a web browser and select the OTA update option.
   * **Direct Access Point (AP) connection:**
     * Connect directly to the Wi-Fi network broadcast by the device.
     * Open your browser and navigate to the static IP address: **`http://192.168.4.4`**

### Additional Capabilities (SPIFFS)
Besides upgrading the main application firmware, the built-in OTA/web interface also allows you to **manage and update all files stored in the SPIFFS partition** (such as images, wallpapers, configuration assets, or web resources).

---

## 🇵🇱 Polski

### Informacje o pliku
W tym folderze znajduje się **goły plik binarny programu (`.bin`)** spakowany do archiwum **`.zip`**, przygotowany do aktualizacji bezprzewodowej **OTA (Over-The-Air)**.

> **Ważne:** Przed rozpoczęciem aktualizacji musisz **rozpakować archiwum `.zip`**, aby uzyskać właściwy plik `.bin`!

Służy on do szybkiej aktualizacji już zaprogramowanego urządzenia bezpośrednio z poziomu jego interfejsu, bez konieczności podłączania kabla USB.

### Jak wykonać aktualizację OTA?
1. **Rozpakuj** pobrane archiwum `.zip` na komputerze lub telefonie, aby wyciągnąć plik `.bin`.
2. Wgraj rozpakowany plik `.bin` z poziomu interfejsu projektu poprzez sieć TCP/IP na dwa sposoby:
   * **Przez lokalny router Wi-Fi:**
     * Połącz urządzenie oraz komputer/telefon z tą samą domową siecią Wi-Fi.
     * Wejdź w przeglądarce na adres IP przydzielony urządzeniu przez router i wybierz opcję aktualizacji OTA.
   * **Bezpośrednio przez sieć urządzenia (tryb AP):**
     * Połącz się bezpośrednio z siecią Wi-Fi rozgłaszaną przez urządzenie.
     * Otwórz przeglądarkę i wejdź pod stały adres IP: **`http://192.168.4.4`**

### Dodatkowe możliwości (Partycja SPIFFS)
Wbudowany interfejs webowy/OTA umożliwia nie tylko aktualizację samego oprogramowania układowego (`.bin`), ale także **wszelakie aktualizacje plików w partycji SPIFFS** (np. grafik, zdjęć, zasobów interfejsu czy plików konfiguracyjnych).

---

![Screenshot](OTA.jpg) 

---