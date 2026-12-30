#pragma once

#include "Match.hpp"
#include "Session.hpp"
#include "Spots.hpp"

#include <map>
#include <set>
#include <string>
#include <vector>

// Reopens the saved windows and puts each where it was. Every tiled window has
// its place from the start: a spot holds it until the window is there, so
// nothing has to move for a slow app.
class Restore {
  public:
    explicit Restore(int events); // events: Hyprland::listen()

    void run();               // the main part, until every app has opened and things are quiet
    bool watch(double until); // places what turns up later; true if anything did
    bool active();            // is there still something to wait for

    std::vector<Entry> pending();                            // saved windows that have not turned up yet
    void               save();                               // the places everything should get: a canvas hides the real layout
    void               correct(std::vector<Entry>& entries); // what the save would get wrong while a place is empty

  private:
    using Window = Hyprland::Window;

    // Where the windows of a workspace were when last looked at.
    using Shape = std::map<std::string, Hyprland::Box>;

    void holdPlaces();
    void launch();
    bool step();
    void noteClosed(int i);
    void put(int i, const Window& window);
    bool trade(int i, const Window& window);
    void place(const Entry& entry, Window window);
    void letGo();
    bool isUp(const std::string& tag);
    void release(int i);
    void giveUp(int i);
    void askForMore();
    void start(int i, const Command& command);
    void unpark(const std::vector<Window>& all);
    void noteChanges(const std::vector<Window>& all);
    void arrange(const std::string& workspace, const std::vector<Window>& all);
    bool settled(const std::string& workspace, const std::vector<Window>& open);

    bool             holds(int i) const; // is place i still kept by a spot
    std::vector<int> tiledOn(const std::string& workspace) const;
    std::vector<int> missing() const;
    std::string      nameOf(int i) const;

    int                                                             m_events;
    Spots                                                           m_spots;
    std::vector<Entry>                                              m_entries;
    std::map<std::string, int>                                      m_launches; // tag -> the entry that starts it
    std::set<std::string>                                           m_ignore;   // open before the restore began
    Claims                                                          m_claims;
    std::map<std::string, std::string>                              m_ids;     // address -> Hyprland's own number for that window
    std::map<int, std::string>                                      m_place;   // entry -> address of what is in its place
    std::map<int, int>                                              m_spotFor; // entry -> number of its spot
    std::map<int, std::string>                                      m_spotAddress;
    std::map<int, double>                                           m_closed;  // entry -> when a window of it closed again
    std::set<int>                                                   m_stayed;  // entries whose window was open for a while before it closed
    std::map<std::string, double>                                   m_sign;    // tag -> last sign of life
    std::set<int>                                                   m_givenUp; // closed by the user: nobody waits for these
    std::set<int>                                                   m_asked;   // opened with a command of their own
    std::set<std::string>                                           m_loose;   // workspaces still to be arranged
    std::set<std::string>                                           m_changed; // workspaces the user has rearranged
    std::map<std::string, std::map<std::set<std::string>, Shape>>   m_shapes;  // workspace -> layout, by the windows there
    std::map<std::string, std::pair<std::set<std::string>, double>> m_busy;
    std::set<std::string>                                           m_canvases, m_seen;
    std::string                                                     m_settings;
    double                                                          m_began, m_lastChange, m_lastLook = 0;
    bool                                                            m_finished = false;
};
